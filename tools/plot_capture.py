#!/usr/bin/env python3
"""Анотований фрагмент запису логічного аналізатора (ЛР3): реакція на кнопку без DUMP і під час DUMP.
Запуск: python3 tools/plot_capture.py docs/captures/V_capture.vcd docs/captures/v_capture_annotated.png"""
import sys
import pathlib
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from analyze_vcd import read_vcd

INK, MUTED, ACCENT = "#1f2328", "#8c959f", "#c2410c"
LANES = [("BTN", "кнопка (PC13)"), ("P_REACT", "реакція (PB4)"), ("P_IMU", "задача IMU (PB3)"),
         ("P_UART", "вивід UART (PB5)")]


def trace(ax, edges, y, t0, t1):
    xs, ys = [], []
    lvl = edges[0][1] if edges else 0
    for t, v in edges:
        if t < t0:
            lvl = v
            continue
        if t > t1:
            break
        xs += [t, t]
        ys += [lvl, v]
        lvl = v
    xs = [t0] + xs + [t1]
    ys = [ys[0] if ys else lvl] + ys + [lvl]
    ax.plot([(x - t0) / 1e6 for x in xs], [y + 0.7 * v for v in ys], color=INK, lw=1.0, drawstyle="default")


def panel(ax, e, t0, t1, title):
    for i, (ch, label) in enumerate(LANES):
        y = (len(LANES) - 1 - i) * 1.2
        trace(ax, e.get(ch, []), y, t0, t1)
        ax.text(-0.01, y + 0.35, label, transform=ax.get_yaxis_transform(), ha="right", va="center",
                fontsize=9, color=INK)
    ax.set_yticks([])
    ax.set_xlim(0, (t1 - t0) / 1e6)
    ax.set_ylim(-0.4, len(LANES) * 1.2)
    for s in ("top", "right", "left"):
        ax.spines[s].set_visible(False)
    ax.spines["bottom"].set_color(MUTED)
    ax.tick_params(colors=MUTED, labelsize=8)
    ax.set_xlabel("мс від початку фрагмента", fontsize=8, color=MUTED)
    ax.set_title(title, fontsize=10, color=INK, loc="left")


def main():
    vcd = sys.argv[1] if len(sys.argv) > 1 else "docs/captures/V_capture.vcd"
    out = sys.argv[2] if len(sys.argv) > 2 else "docs/captures/v_capture_annotated.png"
    e = read_vcd(vcd)
    btn = e["BTN"][1:]
    presses, last = [], None
    for t, v in btn:
        if v == 0 and (last is None or t - last >= 30e6):
            presses.append(t)
        last = t
    react = [t for t, v in e["P_REACT"] if v == 1]
    fig, (a1, a2) = plt.subplots(2, 1, figsize=(11, 6.4), gridspec_kw={"hspace": 0.55})
    # (а) натискання без довгої операції
    p = presses[0]
    r = [x for x in react if x > p][0]
    t0 = p - 10e6
    panel(a1, e, t0, p + 60e6, "а) Натискання без довгої операції: реакція через %.1f мс" % ((r - p) / 1e6))
    yb, yr = 3 * 1.2 + 0.85, 2 * 1.2 + 0.85
    a1.annotate("", xy=((r - t0) / 1e6, yr), xytext=((p - t0) / 1e6, yr),
                arrowprops=dict(arrowstyle="<->", color=ACCENT, lw=1.2))
    a1.text(((p + r) / 2 - t0) / 1e6, yr - 0.02, "%.1f мс = антидребезг 20 мс + рядок [LOG] (~16 мс), що якраз друкувався" % ((r - p) / 1e6),
            ha="center", va="center", fontsize=8.5, color=ACCENT,
            bbox=dict(facecolor="white", edgecolor="none", pad=1.5))
    a1.axvline((p - t0) / 1e6, color=ACCENT, lw=0.8, ls=":")
    # (б) натискання під час DUMP
    lost = [x for i, x in enumerate(presses) if not [y for y in react if x < y < (presses[i + 1] if i + 1 < len(presses) else 1e18)]][0]
    u = [(t, v) for t, v in e["P_UART"]]
    d0 = max(t for t, v in u if v == 1 and t < lost - 100e6) if False else None
    t0 = lost - 450e6
    t1 = lost + 1000e6
    panel(a2, e, t0, t1, "б) Натискання 400 мс під час DUMP: реакції немає, IMU стоїть ~1,18 с")
    a2.axvspan((lost - t0) / 1e6, (lost + 400e6 - t0) / 1e6, color=ACCENT, alpha=0.08, lw=0)
    a2.text((lost + 200e6 - t0) / 1e6, 3 * 1.2 + 0.3, "натискання 400 мс - втрачено", ha="center",
            fontsize=8.5, color=ACCENT, bbox=dict(facecolor="white", edgecolor="none", pad=1.5))
    imu = [t for t, v in e["P_IMU"] if v == 1 and t0 < t < t1]
    gaps = [(a, b) for a, b in zip(imu, imu[1:]) if b - a > 100e6]
    if gaps:
        a, b = gaps[0]
        y = 1 * 1.2 + 0.85
        a2.annotate("", xy=((b - t0) / 1e6, y), xytext=((a - t0) / 1e6, y),
                    arrowprops=dict(arrowstyle="<->", color=ACCENT, lw=1.2))
        a2.text(((a + b) / 2 - t0) / 1e6, y - 0.02, "немає жодного опитування IMU: %.0f мс" % ((b - a) / 1e6),
                ha="center", va="center", fontsize=8.5, color=ACCENT,
            bbox=dict(facecolor="white", edgecolor="none", pad=1.5))
    fig.text(0.01, 0.005, "Wokwi (симуляція), запис логічного аналізатора, сценарій V_capture, збірка e92f085",
             fontsize=7.5, color=MUTED)
    fig.savefig(out, dpi=150, bbox_inches="tight", facecolor="white")
    print("Записано", out)


if __name__ == "__main__":
    main()
