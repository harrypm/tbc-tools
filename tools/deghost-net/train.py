"""Trains the deghost network and exports it to ONNX.

usage: train.py train.pt out.onnx [epochs]
Input: line (909) and spec (176) features. Output (721, 3) per delay bin -360..360:
  logit that an echo sits within half a sample of the bin, its amplitude, its offset from the bin.
"""
import sys
import torch
import torch.nn as nn
from features import N_BINS, TAU_MAX


class DeghostNet(nn.Module):
    def __init__(self, line_len=909, spec_len=176):
        super().__init__()
        def block(ci, co, k):
            return nn.Sequential(nn.Conv1d(ci, co, k, padding=k // 2), nn.BatchNorm1d(co), nn.ReLU(),
                                 nn.Conv1d(co, co, k, padding=k // 2), nn.BatchNorm1d(co), nn.ReLU(), nn.MaxPool1d(2))
        # A 1x1 squeeze before flattening keeps the model small enough to embed (a few MB)
        self.line = nn.Sequential(block(1, 32, 9), block(32, 48, 9), block(48, 64, 9), block(64, 64, 9),
                                  nn.Conv1d(64, 16, 1), nn.ReLU())
        self.spec = nn.Sequential(block(1, 32, 7), block(32, 48, 7), block(48, 64, 7), nn.Conv1d(64, 16, 1), nn.ReLU())
        with torch.no_grad():
            nl = self.line(torch.zeros(1, 1, line_len)).numel()
            ns = self.spec(torch.zeros(1, 1, spec_len)).numel()
        self.head = nn.Sequential(nn.Linear(nl + ns, 384), nn.ReLU(), nn.Dropout(0.1),
                                  nn.Linear(384, 256), nn.ReLU(), nn.Linear(256, N_BINS * 3))

    def forward(self, line, spec):
        a = self.line(line.unsqueeze(1)).flatten(1)
        b = self.spec(spec.unsqueeze(1)).flatten(1)
        return self.head(torch.cat([a, b], 1)).view(-1, N_BINS, 3)


def targets(label):
    """label (B, 3, 4): [present, tau, amp, -] -> heat (B, N), amp (B, N), off (B, N), mask (B, N)"""
    B = label.shape[0]
    heat = torch.zeros(B, N_BINS, device=label.device)
    amp = torch.zeros_like(heat); off = torch.zeros_like(heat); mask = torch.zeros_like(heat)
    for k in range(label.shape[1]):
        p = label[:, k, 0] > 0
        tau = label[:, k, 1]
        idx = (tau.round() + TAU_MAX).long().clamp(0, N_BINS - 1)
        r = torch.arange(B, device=label.device)[p]
        heat[r, idx[p]] = 1.0
        amp[r, idx[p]] = label[p, k, 2]
        off[r, idx[p]] = (tau - tau.round())[p]
        mask[r, idx[p]] = 1.0
    return heat, amp, off, mask


def main():
    data = torch.load(sys.argv[1])
    out = sys.argv[2]
    epochs = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    dev = 'cuda'
    line, spec, label = data['line'].to(dev), data['spec'].to(dev), data['label'].to(dev)
    n = line.shape[0]
    perm = torch.randperm(n, device=dev)
    nv = n // 20
    val, tr = perm[:nv], perm[nv:]
    net = DeghostNet(line.shape[1], spec.shape[1]).to(dev)
    opt = torch.optim.AdamW(net.parameters(), lr=1e-3, weight_decay=1e-4)
    steps = epochs * (tr.numel() // 256)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=2e-3, total_steps=steps)
    bce = nn.BCEWithLogitsLoss(pos_weight=torch.tensor(50.0, device=dev))

    def loss_of(idx, train):
        o = net(line[idx], spec[idx])
        heat, amp, off, mask = targets(label[idx])
        l_heat = bce(o[..., 0], heat)
        m = mask.sum().clamp(min=1)
        l_amp = ((o[..., 1] - amp).abs() * mask).sum() / m
        l_off = ((o[..., 2] - off).abs() * mask).sum() / m
        return l_heat + 5.0 * l_amp + l_off, o, heat

    for ep in range(epochs):
        net.train()
        sh = tr[torch.randperm(tr.numel(), device=dev)]
        tot = 0.0
        for i in range(0, sh.numel() - 255, 256):
            idx = sh[i:i + 256]
            l, _, _ = loss_of(idx, True)
            opt.zero_grad(); l.backward(); opt.step(); sched.step()
            tot += l.item()
        net.eval()
        with torch.no_grad():
            lv, o, heat = loss_of(val[:4000], False)
            pred = torch.sigmoid(o[..., 0]) > 0.5
            tp = (pred & (heat > 0)).sum().item(); fp = (pred & (heat == 0)).sum().item(); fn = ((~pred) & (heat > 0)).sum().item()
        print(f'epoch {ep + 1}/{epochs}  train {tot / (sh.numel() // 256):.4f}  val {lv.item():.4f}  '
              f'recall {tp / max(1, tp + fn):.3f}  precision {tp / max(1, tp + fp):.3f}', flush=True)

    net.eval().cpu()
    torch.save(net.state_dict(), out + '.pth')
    torch.onnx.export(net, (torch.zeros(1, line.shape[1]), torch.zeros(1, spec.shape[1])), out,
                      input_names=['line', 'spec'], output_names=['bins'], opset_version=17, dynamo=False)
    print('exported', out)


if __name__ == '__main__':
    main()
