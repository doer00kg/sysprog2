#!/usr/bin/env python3
"""Розбір логів сценаріїв ЛР3 (docs/metrics/logs/*.log) у таблиці docs/metrics/results.md.

Формат рядків прошивки (по одній метриці в рядку, key=value):
  BOOT fw=<git> cpu_mhz=48
  EVT t_us=<час МК> name=<подія> [ключі...]
  STATS begin fw=... period_ms=5 burn_us=0 ...  /  STATS end
  STAT|LAT name=<x> n= min_us= avg_us= max_us=
  JIT name=imu period_us= n= min_us= max_us= missed= p99_le_us= hist=...
  LOAD / UART / RX / BTN / MOTION / IMU / MEM key=value ...
  [LOG] t_ms=... samples=... load_pct=...
Час береться з МК (мітки t_us), а не з моменту приходу рядка на хост.

Запуск: python3 tools/analyze_logs.py [каталог_логів]
"""
import json
import pathlib
import re
import statistics
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
LOGS = ROOT / "docs" / "metrics" / "logs"
SCEN = ROOT / "tools" / "scenarios"


def scen_presses(name):
    """Скільки натискань кнопки робить сценарій (з YAML). Лічильник прошивки BTN presses
    рахує пачки фронтів і може дати +1 від дребезгу, тож втрати рахуємо від сценарію."""
    f = SCEN / f"{name}.yaml"
    if not f.exists():
        return None
    return len(re.findall(r"part-id: btn\s+control: pressed\s+value: 1", f.read_text(encoding="utf-8")))
OUT_MD = ROOT / "docs" / "metrics" / "results.md"
OUT_JSON = ROOT / "docs" / "metrics" / "results.json"

# Вимоги (docs/PRD.md, docs/tasks.md). Порівнюється МАКСИМУМ (або мінімум для частоти).
REQ = {
    "imu_rate_min": 190,        # FR-03: опитувань за секунду, не менше
    "imu_gap_max_us": 10000,    # NFR-01: інтервал між опитуваннями не більше 2 періодів
    "btn_lat_max_us": 50000,    # NFR-02: реакція на кнопку (з антидребезгом 20 мс)
    "motion_lat_max_us": 50000, # FR-10: рух -> нова ширина PWM на виході
    "cmd_lat_max_us": 100000,   # NFR-03: команда -> початок відповіді
}

KV = re.compile(r"(\w+)=([^\s]+)")


def num(v):
    try:
        return int(v, 0) if v.lower().startswith("0x") else int(v)
    except ValueError:
        return v


def kv(line):
    return {k: num(v) for k, v in KV.findall(line)}


def parse_log(path):
    res = {"name": path.stem, "fw": None, "evt": [], "stats": [], "log": [], "events": 0, "pong": []}
    cur = None
    text = path.read_text(encoding="utf-8", errors="replace")
    # wokwi-cli пише рядки, на які чекав крок wait-serial, без переведення рядка
    # ("READYOK RESETEVT ..."): розділяємо їх назад за відомими початками рядків.
    text = re.sub(r"(READY|OK RESET|STATS end|DUMP end)(?=[A-Z\[])", r"\1\n", text)
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("BOOT "):
            res["fw"] = kv(line).get("fw")
        elif line.startswith("EVT "):
            res["evt"].append(kv(line))
        elif line.startswith("STATS begin"):
            cur = {"params": kv(line), "STAT": {}, "LAT": {}}
        elif line.startswith("STATS end"):
            if cur is not None:
                res["stats"].append(cur)
            cur = None
        elif cur is not None:
            head = line.split(" ", 1)[0]
            d = kv(line)
            if head in ("STAT", "LAT"):
                cur[head][d.get("name")] = d
            elif head in ("JIT", "LOAD", "UART", "RX", "BTN", "MOTION", "IMU", "MEM"):
                cur[head] = d
        elif line.startswith("[LOG]"):
            res["log"].append(kv(line))
        elif line.startswith("[EVENT]"):
            res["events"] += 1
        elif line.startswith("PONG"):
            res["pong"].append(kv(line).get("lat_us"))
    return res


def last_stats(r):
    return r["stats"][-1] if r["stats"] else None


def g(st, kind, name, field):
    try:
        d = st[kind][name]
        if d.get("n") == 0 and field != "n":
            return None  # подій не було: значення 0 було б оманливим
        return d[field]
    except (KeyError, TypeError):
        return None


def fmt_us(v):
    if v is None:
        return "-"
    if isinstance(v, str):
        return v
    if v >= 10000:
        return f"{v / 1000:.1f} мс"
    if v >= 1000:
        return f"{v / 1000:.2f} мс"
    return f"{v} мкс"


def samples_min(r):
    # перший рядок [LOG] неповний (від старту), тому його пропускаємо
    xs = [x.get("samples") for x in r["log"][1:] if isinstance(x.get("samples"), int)]
    return (min(xs), round(statistics.mean(xs), 1)) if xs else (None, None)


def max_gap_us(st):
    j = st.get("JIT") if st else None
    if not j:
        return None
    return j["period_us"] + j["max_us"]


def verdict(ok):
    return "виконано" if ok else "**не виконано**"


def table(rows, head):
    out = ["| " + " | ".join(head) + " |", "|" + "---|" * len(head)]
    for r in rows:
        out.append("| " + " | ".join("-" if c is None else str(c) for c in r) + " |")
    return "\n".join(out)


def scenario_detail(r):
    st = last_stats(r)
    lines = [f"### {r['name']}", ""]
    if not st:
        lines.append("Немає блоку STATS у лозі (сценарій не завершився?).\n")
        return "\n".join(lines)
    p = st["params"]
    lines.append(f"Збірка `{r['fw']}`, період IMU {p.get('period_ms')} мс, BURN {p.get('burn_us')} мкс, "
                 f"LOG={p.get('log')}, FAULT={p.get('fault')}.\n")
    rows = []
    for kind in ("STAT", "LAT"):
        for name, d in st[kind].items():
            rows.append([kind, name, d.get("n"), fmt_us(d.get("min_us")), fmt_us(d.get("avg_us")),
                         fmt_us(d.get("max_us"))])
    lines.append(table(rows, ["тип", "назва", "n", "min", "avg", "max"]))
    j = st.get("JIT", {})
    if j:
        lines.append("")
        lines.append(f"Джитер IMU: n={j.get('n')}, min {fmt_us(j.get('min_us'))}, max {fmt_us(j.get('max_us'))}, "
                     f"99 % не гірше {fmt_us(j.get('p99_le_us'))}, пропущено запусків {j.get('missed')}, "
                     f"гістограма |джитер| (<50, <100, <250, <500 мкс, <1, <2, <5, ≥5 мс): `{j.get('hist')}`.")
    extra = []
    for k in ("LOAD", "UART", "RX", "BTN", "MOTION", "IMU", "MEM"):
        if k in st:
            extra.append(f"`{k} " + " ".join(f"{a}={b}" for a, b in st[k].items()) + "`")
    lines.append("")
    lines += [f"- {e}" for e in extra]
    smin, savg = samples_min(r)
    if smin is not None:
        lines.append(f"- Опитувань IMU за секунду з `[LOG]`: min {smin}, середнє {savg}")
    lines.append("")
    return "\n".join(lines)


def main():
    global OUT_MD, OUT_JSON
    logdir = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else LOGS
    if len(sys.argv) > 2:   # ЛР4: результати поруч з логами варіанта
        OUT_MD = pathlib.Path(sys.argv[2]).resolve()
        OUT_JSON = OUT_MD.with_suffix(".json")
    runs = {p.stem: parse_log(p) for p in sorted(logdir.glob("*.log"))}
    if not runs:
        print(f"Немає логів у {logdir}")
        return 1
    md = [f"# Результати вимірювань: {logdir.name}", "",
          "Згенеровано `tools/analyze_logs.py` з логів `docs/metrics/logs/`. Усі часові значення отримано "
          "**в симуляторі Wokwi** (форма B), лічильником тактів прошивки (ЛР3: SysTick + HAL-тік; ЛР4: TIM14 + HAL-тік; 48 МГц).", ""]
    fws = sorted({str(r["fw"]) for r in runs.values()})
    md.append(f"Збірки в логах: {', '.join('`' + f + '`' for f in fws)}"
              + (" - **увага: різні збірки!**" if len(fws) > 1 else " (одна збірка для всіх сценаріїв)."))
    md.append("")

    # ---- Зведена таблиця S1/S2/S3 ----
    cols = [n for n in ("S1_idle", "S2_nominal", "S3_worst", "L_longop", "E_events") if n in runs]
    sts = {n: last_stats(runs[n]) for n in cols}

    def row(title, fn, req_txt="", is_time=False):
        vals = []
        for n in cols:
            try:
                v = fn(sts[n], runs[n]) if sts[n] else None
            except (KeyError, TypeError):
                v = None
            vals.append(fmt_us(v) if is_time and isinstance(v, int) else v)
        return [title] + vals + [req_txt]

    rows = [
        row("Час задачі IMU, max", lambda s, r: g(s, "STAT", "imu", "max_us"), req_txt="< 5 мс (період)", is_time=True),
        row("Час читання I2C, avg", lambda s, r: g(s, "STAT", "i2c_read", "avg_us"), is_time=True),
        row("Найдовший прохід циклу, max", lambda s, r: g(s, "STAT", "loop", "max_us"), is_time=True),
        row("Максимальний інтервал між опитуваннями IMU", lambda s, r: max_gap_us(s), req_txt="≤ 10 мс (NFR-01)", is_time=True),
        row("Пропущені опитування IMU", lambda s, r: s.get("JIT", {}).get("missed"), req_txt="0 (NFR-01)"),
        row("Опитувань/с, min з [LOG]", lambda s, r: samples_min(r)[0], req_txt="≥ 190 (FR-03)"),
        row("Реакція на кнопку, затримка max", lambda s, r: g(s, "LAT", "btn", "max_us"), req_txt="≤ 50 мс (NFR-02)", is_time=True),
        row("Натискань: у сценарії / оброблено", lambda s, r: f"{scen_presses(r['name'])} / {s.get('BTN', {}).get('toggles')}",
            req_txt="без втрат (FR-08)"),
        row("Рух → PWM, затримка max", lambda s, r: g(s, "LAT", "motion", "max_us"), req_txt="< 50 мс (FR-10)", is_time=True),
        row("Команда → відповідь, затримка max", lambda s, r: g(s, "LAT", "cmd", "max_us"), req_txt="≤ 100 мс (NFR-03)", is_time=True),
        row("Втрачено байтів UART RX", lambda s, r: s.get("RX", {}).get("dropped")),
        row("Завантаження CPU, max %", lambda s, r: s.get("LOAD", {}).get("max_pct")),
        row("Глибина стека, байт", lambda s, r: s.get("MEM", {}).get("stack_used"), req_txt="≤ 1024 (резерв)"),
    ]
    md += ["## Зведення за сценаріями", "", table(rows, ["Метрика"] + cols + ["Вимога"]), ""]

    # ---- Вердикти за вимогами (за S3, найгірший випадок) ----
    if "S3_worst" in runs and sts.get("S3_worst"):
        s3 = sts["S3_worst"]
        s1 = sts.get("S1_idle")
        checks = []

        def add(req, metric, v1, v3, ok3, ok1):
            checks.append([req, metric, v1, v3, verdict(ok1) + " / " + verdict(ok3)])

        s1min = samples_min(runs["S1_idle"])[0] if "S1_idle" in runs else None
        s3min = samples_min(runs["S3_worst"])[0]
        add("FR-03", "опитувань/с, min", s1min, s3min,
            s3min is not None and s3min >= REQ["imu_rate_min"], s1min is not None and s1min >= REQ["imu_rate_min"])
        gap1, gap3 = max_gap_us(s1), max_gap_us(s3)
        add("NFR-01", "інтервал IMU, max", fmt_us(gap1), fmt_us(gap3),
            gap3 is not None and gap3 <= REQ["imu_gap_max_us"], gap1 is not None and gap1 <= REQ["imu_gap_max_us"])
        b1, b3 = g(s1, "LAT", "btn", "max_us"), g(s3, "LAT", "btn", "max_us")
        sp3 = scen_presses("S3_worst")
        lost3 = max(0, (sp3 if sp3 is not None else s3.get("BTN", {}).get("presses", 0)) - s3.get("BTN", {}).get("toggles", 0))
        add("NFR-02 / FR-08", "кнопка: затримка max, втрати", fmt_us(b1), f"{fmt_us(b3)}, втрачено {lost3}",
            b3 is not None and b3 <= REQ["btn_lat_max_us"] and lost3 <= 0, b1 is None or b1 <= REQ["btn_lat_max_us"])
        m1, m3 = g(s1, "LAT", "motion", "max_us"), g(s3, "LAT", "motion", "max_us")
        m2 = g(sts.get("S2_nominal"), "LAT", "motion", "max_us") if sts.get("S2_nominal") else None
        add("FR-10", "рух → PWM, max (S2 / S3)", fmt_us(m2), fmt_us(m3),
            m3 is not None and m3 < REQ["motion_lat_max_us"], m2 is not None and m2 < REQ["motion_lat_max_us"])
        c3 = g(s3, "LAT", "cmd", "max_us")
        add("NFR-03", "команда → відповідь, max", fmt_us(g(s1, "LAT", "cmd", "max_us")), fmt_us(c3),
            c3 is not None and c3 <= REQ["cmd_lat_max_us"], True)
        md += ["## Вердикти за вимогами (максимум, не середнє)", "",
               "Друга колонка вердикту - S3. Вимога вважається виконаною лише тоді, коли максимум у S3 її не перевищує "
               "(методичка, п. 6.3).", "",
               table(checks, ["Вимога", "Метрика", "S1 (або S2)", "S3", "Вердикт S1 / S3"]), ""]

    # ---- Довга операція: виміряно vs розрахунок ----
    dumps = [e for r in runs.values() for e in r["evt"] if e.get("name") == "dump_done"]
    if dumps:
        d = [e["dur_us"] for e in dumps]
        c = dumps[0]["calc_us"]
        md += ["## DUMP: виміряно і розрахунок", "",
               f"Обсяг {dumps[0]['bytes']} байт; розрахунок 10 біт/байт на 115200 бод = {fmt_us(c)}. "
               f"Виміряно (n={len(d)}): min {fmt_us(min(d))}, середнє {fmt_us(int(statistics.mean(d)))}, max {fmt_us(max(d))}; "
               f"відхилення середнього від розрахунку {100 * (statistics.mean(d) - c) / c:+.1f} %.", ""]

    # ---- Старт ----
    st_rows = []
    for n, r in runs.items():
        ev = {e.get("name"): e.get("t_us") for e in r["evt"]}
        if "first_sample" in ev:
            st_rows.append([n, fmt_us(ev.get("boot")), fmt_us(ev.get("selftest_done")), fmt_us(ev.get("first_sample"))])
    if st_rows:
        md += ["## Старт (6.2.7): час від скидання МК", "",
               table(st_rows, ["Сценарій", "BOOT", "самотест завершено", "перше опитування IMU"]), ""]

    # ---- Пошук точки зламу ----
    if "B_break" in runs:
        rows = []
        for st in runs["B_break"]["stats"]:
            p = st["params"]
            j = st.get("JIT", {})
            n = j.get("n", 0)
            rate = round(n / 8.0, 1)
            target = 1000 / p["period_ms"]
            ok = j.get("missed", 0) == 0 and rate >= 0.95 * target
            rows.append([p["period_ms"], p["burn_us"], f"{target:.0f}", rate, fmt_us(g(st, "STAT", "imu", "avg_us")),
                         fmt_us(g(st, "STAT", "imu", "max_us")), fmt_us(j.get("max_us")), j.get("missed"),
                         st.get("LOAD", {}).get("max_pct"), "так" if ok else "**ні**"])
        md += ["## Точка зламу (6.2.5)", "",
               "Кожен рядок - 8 с роботи. Частота - кількість інтервалів джитера за 8 с.", "",
               table(rows, ["період, мс", "BURN, мкс", "ціль, Гц", "факт, Гц", "IMU avg", "IMU max", "джитер max",
                            "пропущено", "CPU max %", "встигає"]), ""]

    # ---- Відмова датчика ----
    if "F_fault" in runs:
        rows = []
        labels = ["норма", "FAULT 1 (NACK)", "FAULT 2 (timeout)", "відновлення (FAULT 0)"]
        for i, st in enumerate(runs["F_fault"]["stats"]):
            rows.append([labels[i] if i < len(labels) else i, fmt_us(g(st, "STAT", "i2c_read", "max_us")),
                         fmt_us(g(st, "STAT", "loop", "max_us")), fmt_us(max_gap_us(st)),
                         fmt_us(g(st, "LAT", "btn", "max_us")), st.get("IMU", {}).get("read_err"),
                         fmt_us(g(st, "LAT", "motion", "max_us"))])
        md += ["## Відмова пристрою I2C (6.2.4)", "",
               table(rows, ["Режим", "читання I2C max", "прохід циклу max", "інтервал IMU max", "кнопка max",
                            "помилок читання", "рух → PWM max"]), ""]

    # ---- Потік команд ----
    if "U_flood" in runs:
        rows = []
        for i, st in enumerate(runs["U_flood"]["stats"]):
            rx = st.get("RX", {})
            rows.append(["без DUMP" if i == 0 else "під час DUMP", rx.get("bytes"), rx.get("dropped"),
                         rx.get("overruns"), rx.get("lines"), rx.get("unknown"), fmt_us(g(st, "LAT", "cmd", "max_us"))])
        md += ["## Потік команд UART (6.2.3)", "",
               "Кожна пачка - 40 команд `PING` (200 байт) без пауз; кільцевий буфер прийому 127 байт.", "",
               table(rows, ["Умова", "прийнято байт", "втрачено (буфер)", "ORE", "рядків", "зіпсованих",
                            "команда → відповідь max"]), ""]

    # ---- Тривала робота ----
    if "T_long" in runs and runs["T_long"]["stats"]:
        rows = []
        for st in runs["T_long"]["stats"]:
            rows.append([fmt_us(st["params"].get("t_us")), g(st, "STAT", "imu", "n"), fmt_us(g(st, "STAT", "imu", "max_us")),
                         st.get("JIT", {}).get("missed"), fmt_us(g(st, "LAT", "motion", "max_us")),
                         st.get("MEM", {}).get("stack_used"), st.get("MEM", {}).get("heap_used")])
        md += ["## Тривала робота (6.2.6)", "",
               "Лічильники не скидаються: видно, чи переживають метрики переповнення 32-бітного лічильника тактів (кожні ~89,5 с).", "",
               table(rows, ["час МК", "опитувань IMU", "IMU max", "пропущено", "рух → PWM max", "стек", "heap"]), ""]

    md += ["## Деталі за сценаріями", ""]
    for r in runs.values():
        md.append(scenario_detail(r))

    OUT_MD.parent.mkdir(parents=True, exist_ok=True)
    OUT_MD.write_text("\n".join(md) + "\n", encoding="utf-8")
    OUT_JSON.write_text(json.dumps(runs, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"Записано {OUT_MD} і {OUT_JSON} ({len(runs)} логів)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
