"""Features the deghost network sees, computed exactly as tbc-analyse does (deghost.cpp, neuralFeatures).

From a set of fields (F, H, W) of one source:
  line: the mean of the picture lines, relative to blanking, in units of the sync depth (W values)
  spec: the log power spectrum of the line derivative over the analysis band, minus a cubic fit
"""
import math
import torch

N_FFT = 1024
LINE_LEN = 909          # PAL-M / NTSC-width 4fsc lines; other widths use the classical detector
TAU_MAX = 360           # output bins cover delays -TAU_MAX .. TAU_MAX
N_BINS = 2 * TAU_MAX + 1


def geometry(width, height, active_start, active_end):
    x0, x1 = active_start + 4, active_end - 4
    ln = x1 - x0 - 1
    y0, y1 = max(10, height // 10), height - 4
    line_rate = 15625.0 if height > 290 else 15734.0
    fs = width * line_rate
    f_lo, f_hi = 0.15e6, min(2.6e6, 0.42 * fs)
    bins = [b for b in range(N_FFT // 2 + 1) if f_lo <= fs * b / N_FFT <= f_hi]
    return dict(x0=x0, ln=ln, y0=y0, y1=y1, b0=bins[0], b1=bins[-1] + 1, active_start=active_start)


def cubic_basis(m, device):
    x = torch.linspace(-1.0, 1.0, m, device=device, dtype=torch.float64)
    B = torch.stack([torch.ones_like(x), x, x * x, x * x * x])
    Q, _ = torch.linalg.qr(B.T)        # orthonormal columns spanning the cubic
    return Q                            # (m, 4)


def features(fields, g):
    """fields: (F, H, W) float tensor (raw 16-bit levels). Returns (line[W], spec[m]) as float32."""
    dev = fields.device
    pic = fields[:, g['y0']:g['y1'], :].float()
    avg = pic.mean(dim=(0, 1)).double()
    xa = max(0, g['active_start'] - 24)
    xb = max(xa + 1, g['active_start'] - 4)
    ref = avg[xa:xb].median()
    tip = avg[:60].min()
    line = ((avg - ref) / max(float(ref - tip), 1.0)).float()

    seg = pic[:, :, g['x0']:g['x0'] + g['ln'] + 1].reshape(-1, g['ln'] + 1)
    d = seg[:, 1:] - seg[:, :-1]
    d = d - d.mean(dim=1, keepdim=True)
    i = torch.arange(g['ln'], device=dev, dtype=torch.float32)
    win = 0.5 - 0.5 * torch.cos(2.0 * math.pi * (i + 0.5) / g['ln'])
    spec = torch.fft.rfft(d * win, n=N_FFT).abs().pow(2).mean(dim=0)
    v = torch.log(spec[g['b0']:g['b1']].double() + 1e-9)
    Q = cubic_basis(v.numel(), dev)
    v = v - Q @ (Q.T @ v)
    return line, v.float()
