#!/usr/bin/env python3
"""Аналіз запису логічного аналізатора (VCD з Wokwi) для ЛР3 і порівняння зі STATS прошивки.

Канали (diagram.json, атрибут channelNames):
  D0 SCL  D1 ADC  D2 PWM  D3 TX  D4 BTN  D5 P_IMU  D6 P_REACT  D7 P_UART

Що рахується «на дроті» (другий спосіб вимірювання, незалежний від лічильника в прошивці):
  - P_IMU: ширина імпульсу = час задачі IMU; відстань між фронтами = період і джитер;
  - BTN (спад, натискання) -> наступний фронт P_REACT = повна затримка реакції на кнопку;
  - P_UART: найдовша неперервна ділянка блокувального виводу (злиття імпульсів з паузою < 2 мс);
  - PWM: період і ширини імпульсів.
Потім ці числа ставляться поруч із рядками STAT/LAT/JIT з логу того самого прогону.

Запуск: python3 tools/analyze_vcd.py docs/captures/V_capture.vcd docs/metrics/logs/V_capture.log
Результат: docs/metrics/vcd_vs_fw.md
"""
import pathlib
import re
import statistics
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_NAMES = ["SCL", "ADC", "PWM", "TX", "BTN", "P_IMU", "P_REACT", "P_UART"]


def read_vcd(path):
    ids, edges, scale = {}, {}, 1
    t = 0
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if line.startswith("$timescale"):
                m = re.search(r"(\d+)\s*(ns|us|ps|ms)", line)
                if m:
                    scale = int(m.group(1)) * {"ps": 1e-3, "ns": 1, "us": 1e3, "ms": 1e6}[m.group(2)]
            elif line.startswith("$var"):
                parts = line.split()
                code, name = parts[3], parts[4]
                if re.fullmatch(r"D[0-7]", name):
                    name = DEFAULT_NAMES[int(name[1])]
                ids[code] = name
                edges[name] = []
            elif line.startswith("#"):
                t = int(line[1:]) * scale  # нс
            elif line and line[0] in "01" and line[1:] in ids:
                ch = ids[line[1:]]
                v = int(line[0])
                if not edges[ch] or edges[ch][-1][1] != v:
                    edges[ch].append((t, v))
    return edges


def pulses(e, level=1):
    """(початок, тривалість) ділянок заданого рівня, нс."""
    return [(t1, t2 - t1) for (t1, v1), (t2, _) in zip(e, e[1:]) if v1 == level]


def rising(e):
    return [t for t, v in e if v == 1]


def falling(e):
    return [t for t, v in e if v == 0]


def stats(xs, unit=1000.0):
    if not xs:
        return None
    xs = [x / unit for x in xs]
    return {"n": len(xs), "min": min(xs), "avg": statistics.mean(xs), "max": max(xs)}


def fmt(s, u="мкс"):
    if not s:
        return "-"
    return f"n={s['n']}, min {s['min']:.1f}, avg {s['avg']:.1f}, max {s['max']:.1f} {u}"


def fw_stats(log):
    res = {}
    if not log or not pathlib.Path(log).exists():
        return res
    block = None
    for line in pathlib.Path(log).read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("STATS begin"):
            block = {}
        elif line.startswith("STATS end"):
            res = block or {}
        elif block is not None and line.split(" ", 1)[0] in ("STAT", "LAT", "JIT"):
            kv = dict(re.findall(r"(\w+)=([^\s]+)", line))
            block[line.split(" ", 1)[0] + ":" + kv.get("name", "")] = kv
    return res


def main():
    vcd = sys.argv[1] if len(sys.argv) > 1 else str(ROOT / "docs/captures/V_capture.vcd")
    log = sys.argv[2] if len(sys.argv) > 2 else str(ROOT / "docs/metrics/logs/V_capture.log")
    e = read_vcd(vcd)
    out = [f"# Логічний аналізатор і лічильник прошивки: `{pathlib.Path(vcd).name}`", "",
           "Запис Wokwi (симуляція): час у VCD - час симуляції, той самий, що лічить SysTick прошивки, "
           "тому різниця між способами - це вартість самого виміру і момент, у який його зроблено.", ""]

    # --- IMU ---
    imu = e.get("P_IMU", [])
    widths = [d for _, d in pulses(imu)]
    starts = rising(imu)
    periods = [b - a for a, b in zip(starts, starts[1:])]
    out += ["## Задача IMU (канал P_IMU)", "",
            f"- Ширина імпульсу (час задачі): {fmt(stats(widths))}",
            f"- Період між запусками: {fmt(stats(periods))}",
            f"- Найбільший інтервал: {max(periods) / 1e6:.2f} мс" if periods else "- немає даних",
            f"- Інтервалів > 10 мс (пропуски): {sum(1 for p in periods if p > 10e6)}"]
    normal = sorted(widths)[len(widths) // 2] if widths else 0
    btn_e = [t for t, _ in e.get("BTN", [])[1:]]
    long_w = [(t, d) for t, d in pulses(imu) if d > normal + 1e6]
    with_btn = [x for x in long_w if any(x[0] - 1e6 < b < x[0] + x[1] for b in btn_e)]
    out += [f"- Медіана часу задачі {normal / 1e3:.0f} мкс; запусків, довших на > 1 мс: {len(long_w)}, "
            f"з них під час дребезгу кнопки: {len(with_btn)}"
            + (f" (до +{max(d for _, d in with_btn) / 1e3 - normal / 1e3:.0f} мкс)" if with_btn else ""), ""]

    # --- Кнопка ---
    btn = e.get("BTN", [])
    react = rising(e.get("P_REACT", []))
    presses, last = [], None
    for t, v in btn[1:]:                      # btn[0] - початковий стан, а не фронт
        if v == 0 and (last is None or t - last >= 30e6):   # спокій 30 мс перед фронтом
            presses.append(t)
        last = t
    lat, lines = [], []
    for i, t in enumerate(presses):
        end = presses[i + 1] if i + 1 < len(presses) else float("inf")
        nxt = [r for r in react if t < r < end]   # реакція має бути до наступного натискання
        if nxt:
            lat.append(nxt[0] - t)
            lines.append(f"  - натискання {i + 1} ({t / 1e6:.1f} мс): реакція через {(nxt[0] - t) / 1e6:.3f} мс")
        else:
            lines.append(f"  - натискання {i + 1} ({t / 1e6:.1f} мс): **реакції немає - натискання втрачено**")
    out += ["## Реакція на кнопку (BTN спад -> P_REACT фронт)", "",
            f"- Натискань на дроті: {len(presses)}, реакцій: {len(react)}, втрачено: {len(presses) - len(lat)}",
            f"- Затримка (лише для оброблених): {fmt(stats(lat, 1e6), 'мс')}"] + lines
    # Скільки переривань дає дребезг і як він розтягує задачу IMU
    bursts = []
    for t, v in btn[1:]:
        if bursts and t - bursts[-1][1] < 30e6:
            bursts[-1][1] = t
            bursts[-1][2] += 1
        else:
            bursts.append([t, t, 1])
    if bursts:
        out.append(f"- Дребезг: {len(bursts)} пачок фронтів, до {max(b[2] for b in bursts)} фронтів за "
                   f"{max(b[1] - b[0] for b in bursts) / 1e6:.2f} мс у пачці")
    out.append("")

    # --- Блокувальний вивід ---
    u = pulses(e.get("P_UART", []))
    merged = []
    for t0, d in u:
        if merged and t0 - (merged[-1][0] + merged[-1][1]) < 2e6:
            merged[-1][1] = t0 + d - merged[-1][0]
        else:
            merged.append([t0, d])
    longest = sorted(merged, key=lambda x: -x[1])[:3]
    out += ["## Блокувальний вивід UART (P_UART)", "",
            "Найдовші ділянки (рядки, між якими пауза < 2 мс, злито в одну ділянку):"]
    out += [f"- з {t0 / 1e6:.1f} мс, тривалість {d / 1e6:.1f} мс" for t0, d in longest]
    out.append("")

    # --- PWM ---
    pwm = e.get("PWM", [])
    pw = [d for _, d in pulses(pwm)]
    pr = rising(pwm)
    pp = [b - a for a, b in zip(pr, pr[1:])]
    if pw:
        widths_set = sorted({round(w / 1e3) for w in pw})
        out += ["## PWM серво", "", f"- Період: {fmt(stats(pp, 1e6), 'мс')}",
                f"- Ширини імпульсів, мкс (унікальні): {widths_set[:12]}{' ...' if len(widths_set) > 12 else ''}", ""]

    # --- Порівняння з прошивкою ---
    fw = fw_stats(log)
    if fw:
        def f(key, field):
            return fw.get(key, {}).get(field, "-")
        out += ["## Порівняння двох способів", "",
                "| Метрика | Лічильник прошивки (STATS) | Логічний аналізатор (VCD) |", "|---|---|---|",
                f"| Час задачі IMU, avg / max | {f('STAT:imu', 'avg_us')} / {f('STAT:imu', 'max_us')} мкс | "
                + (f"{statistics.mean(widths) / 1e3:.1f} / {max(widths) / 1e3:.1f} мкс |" if widths else "- |"),
                f"| Джитер IMU, max | {f('JIT:imu', 'max_us')} мкс | "
                + (f"{(max(periods) - 5e6) / 1e3:.1f} мкс |" if periods else "- |"),
                f"| Реакція на кнопку, avg / max | {f('LAT:btn', 'avg_us')} / {f('LAT:btn', 'max_us')} мкс | "
                + (f"{statistics.mean(lat) / 1e3:.1f} / {max(lat) / 1e3:.1f} мкс |" if lat else "- |"),
                "",
                "Звідки різниця: прошивка ставить мітку натискання в обробнику EXTI (після затримки входу в "
                "переривання), а фронт P_REACT піднімається на кілька інструкцій раніше, ніж рахується LAT; "
                "ширина P_IMU включає виклики platform_probe і перевірку маркера, яких немає в STAT imu "
                "(і навпаки, STAT imu включає вимір часу). Період у VCD рахується між фронтами, у прошивці - між "
                "мітками на початку задачі.", ""]
    # ЛР4: результат поруч з логом варіанта (docs/metrics/lab4/<варіант>/vcd_vs_fw.md)
    dst = (pathlib.Path(log).resolve().parent / "vcd_vs_fw.md") if len(sys.argv) > 2 \
        else ROOT / "docs" / "metrics" / "vcd_vs_fw.md"
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"Записано {dst}")


if __name__ == "__main__":
    main()
