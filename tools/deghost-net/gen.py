"""Training data: real captures with synthetic ghosts added, as features + labels.

usage: gen.py out.pt samples tbc [tbc ...]
Ghosts follow tbc-analyse's model: x = s + sum a * (s[n - tau] - ref), fractional delays by the
same windowed sinc, negative tau = pre-echo (copy of what comes later).
"""
import json, math, random, sys
import numpy as np
import torch
from features import geometry, features, LINE_LEN, TAU_MAX

SINC_BEFORE, SINC_AFTER = 3, 4
FIELDS = 64
PER_WINDOW = 384


def sinc_taps(fr):
    h = []
    half = (SINC_BEFORE + SINC_AFTER + 1) / 2.0
    for k in range(-SINC_BEFORE, SINC_AFTER + 1):
        x = k - fr
        s = 1.0 if abs(x) < 1e-9 else math.sin(math.pi * x) / (math.pi * x)
        h.append(s * (0.5 + 0.5 * math.cos(math.pi * x / half)))
    t = sum(h)
    return [v / t for v in h]


def add_echo(u, tau, amp):
    """u: (F, L) signal minus blanking. Adds amp * u[n - tau] (tau < 0: u[n + |tau|])."""
    if tau < 0:
        return add_echo(u.flip(1), -tau, amp).flip(1)
    whole = int(math.floor(tau))
    h = torch.tensor(sinc_taps(tau - whole), device=u.device, dtype=u.dtype)
    # frac[n] = sum_k h[k] * u[n - k], k = -3..4  (conv1d is a correlation, so flip)
    frac = torch.nn.functional.conv1d(u.unsqueeze(1), h.flip(0).view(1, 1, -1), padding=0).squeeze(1)
    # conv output index j covers n = j + SINC_AFTER
    out = u.clone()
    n0 = whole + SINC_AFTER
    out[:, n0:] += amp * frac[:, : u.shape[1] - n0]
    return out


def random_ghosts():
    r = random.random()
    count = 0 if r < 0.10 else 1 if r < 0.55 else 2 if r < 0.85 else 3
    echoes = []
    while len(echoes) < count:
        mag = math.exp(random.uniform(math.log(5), math.log(TAU_MAX))) if random.random() < 0.5 else random.uniform(5, TAU_MAX)
        pre = random.random() < 0.35
        if pre and mag < 12:
            continue
        tau = -mag if pre else mag
        if any(abs(tau - e[0]) < 3 for e in echoes):
            continue
        amp = math.exp(random.uniform(math.log(0.015), math.log(0.7))) * random.choice((-1, 1))
        echoes.append([tau, amp])
    total = sum(abs(a) for _, a in echoes)
    if total > 0.9:
        for e in echoes:
            e[1] *= 0.9 / total
    return echoes


def main():
    out, samples, files = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    dev = 'cuda'
    srcs = []
    for f in files:
        vp = json.load(open(f + '.json'))['videoParameters']
        w, h = vp['fieldWidth'], vp['fieldHeight']
        assert w == LINE_LEN
        mm = np.memmap(f, '<u2', 'r')
        n = mm.size // (w * h)
        srcs.append((f, mm[: n * w * h].reshape(n, h, w), geometry(w, h, vp['activeVideoStart'], vp['activeVideoEnd'])))
    lines, specs, labels = [], [], []
    while len(lines) < samples:
        f, mm, g = random.choice(srcs)
        stride = random.choice((1, 2, 4, 8))
        start = random.randrange(0, mm.shape[0] - FIELDS * stride)
        win = torch.from_numpy(np.ascontiguousarray(mm[start:start + FIELDS * stride:stride])).to(dev).float()
        Fn, H, W = win.shape
        ref = win[:, g['y0']:g['y1'], max(0, g['active_start'] - 24):g['active_start'] - 4].median()
        flat = (win - ref).reshape(Fn, H * W)
        for _ in range(PER_WINDOW):
            echoes = random_ghosts()
            # every echo copies the clean signal (the model), not the other echoes
            u = flat
            for tau, amp in echoes:
                u = u + (add_echo(flat, tau, amp) - flat)
            x = (u + ref).clamp(0, 65535).reshape(Fn, H, W)
            ln, sp = features(x, g)
            lines.append(ln.cpu()); specs.append(sp.cpu())
            lab = torch.zeros(3, 4)
            for k, (tau, amp) in enumerate(echoes):
                lab[k] = torch.tensor([1.0, tau, amp, 0.0])
            labels.append(lab)
        print(f'{len(lines)}/{samples}  ({f.split("/")[-1]} @ {start})', flush=True)
    torch.save({'line': torch.stack(lines), 'spec': torch.stack(specs), 'label': torch.stack(labels)}, out)


if __name__ == '__main__':
    main()
