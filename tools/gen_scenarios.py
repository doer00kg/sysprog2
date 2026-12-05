#!/usr/bin/env python3
"""Генерує сценарії автоматизації Wokwi (YAML) для ЛР3 у tools/scenarios/.

Сценарій - послідовність кроків симулятора: надіслати команду в UART, натиснути кнопку,
змінити нахил MPU-6050, почекати рядок у виводі. Випадкові моменти натискань беруться з
генератора з фіксованим seed, тому повторна генерація дає ті самі файли (відтворюваність
для ЛР4: ті самі сценарії буде прогнано на FreeRTOS).

Маркер руху: перед кожною зміною нахилу надсилається один байт '!'. Переривання UART
ставить на нього мітку часу; затримка FR-10 рахується від цієї мітки (похибка - час
передачі одного байта, 86,8 мкс).

Запуск:  python3 tools/gen_scenarios.py
"""
import json
import pathlib
import random

ROOT = pathlib.Path(__file__).resolve().parent
OUT = ROOT / "scenarios"
SEED = 20261204


class Scenario:
    def __init__(self, name, title):
        self.name = name
        self.title = title
        self.steps = []
        self.est_ms = 0     # оцінка тривалості в часі симуляції
        self.tilt_state = 0

    # --- примітиви ---
    def wait(self, text, est_ms=0):
        self.steps.append(f"  - wait-serial: '{text}'")
        self.est_ms += est_ms
        return self

    def delay(self, ms):
        ms = int(ms)
        if ms > 0:
            self.steps.append(f"  - delay: {ms}ms")
            self.est_ms += ms
        return self

    def send(self, text):
        esc = text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
        self.steps.append(f'  - write-serial: "{esc}"')
        self.est_ms += len(text) * 0.087
        return self

    def cmd(self, text):
        return self.send(text + "\n")

    def control(self, part, control, value):
        self.steps.append(f"  - set-control:\n      part-id: {part}\n      control: {control}\n      value: {value}")
        return self

    # --- дії продукту ---
    def boot(self):
        return self.wait("READY", 1500)

    def press(self, hold_ms=120):
        self.control("btn", "pressed", 1)
        self.delay(hold_ms)
        self.control("btn", "pressed", 0)
        return self

    def tilt(self, accel_x=None):
        """Маркер '!' і зміна нахилу: по черзі 0 g і -0,5 g по X (тангаж ~ +26,6 градуса)."""
        if accel_x is None:
            self.tilt_state ^= 1
            accel_x = -0.5 if self.tilt_state else 0.0
        self.send("!")
        self.control("imu", "accelX", accel_x)
        return self

    def stats(self):
        self.send("\n")   # дочистити можливий обрізаний рядок після потоку команд
        self.cmd("STATS")
        return self.wait("STATS end", 200)

    def reset(self):
        self.send("\n")
        self.cmd("RESET")
        return self.wait("OK RESET", 50)

    def dump(self):
        """Команда DUMP; запам'ятовуємо момент, щоб дочекатися її завершення паузою.
        (wait-serial тут ненадійний: рядок 'DUMP end' може прийти раніше, ніж почнеться крок.)"""
        self.cmd("DUMP")
        self._dump_t0 = self.est_ms
        return self

    def dump_and_wait(self, total_ms=1600):
        """Дочекатися кінця DUMP: передача ~10,3 КБ триває ~1,2 с (виміряно у Wokwi), беремо із запасом."""
        return self.delay(max(0, total_ms - (self.est_ms - self._dump_t0)))

    def render(self):
        head = [f"name: '{self.title}'", "version: 1", "author: 'Motion-Mirror LR3/LR4 (tools/gen_scenarios.py)'", "steps:"]
        return "\n".join(head + self.steps) + "\n"


def s1_idle():
    s = Scenario("S1_idle", "S1 idle: periodic tasks only")
    s.boot().reset().delay(60000).stats()
    return s


def s2_nominal(rng):
    s = Scenario("S2_nominal", "S2 nominal: motion, recording, rare commands and presses")
    s.boot().reset().cmd("REC")
    for i in range(20):
        s.tilt().delay(1500)
        if i % 5 == 2:          # коротке «заморожування»: HOLD і через 0,8 с знову LIVE
            s.press(150).delay(800).press(150).delay(400)
        else:
            s.delay(1500)
        if i % 4 == 1:
            s.cmd("PING")
    s.cmd("STOP").delay(200).stats()
    return s


def s3_worst(rng):
    s = Scenario("S3_worst", "S3 worst: DUMP + periodic + UART stream + button + motion")
    s.boot().reset().cmd("REC").delay(1000)
    for _ in range(40):
        s.dump()
        s.delay(rng.randint(0, 600))
        s.press(rng.randint(80, 200))
        s.delay(rng.randint(20, 150))
        s.tilt()
        s.send("PING\n" * 8)
        s.dump_and_wait()
        s.delay(rng.randint(150, 400))
    s.cmd("STOP").delay(300).stats()
    return s


def l_longop():
    s = Scenario("L_longop", "6.2.1 long operation vs periodic task")
    s.boot().reset()
    for _ in range(20):
        s.dump().dump_and_wait().delay(500)
    s.stats()
    return s


def e_events(rng):
    s = Scenario("E_events", "6.2.2 button presses at random moments during DUMP (40x)")
    s.boot().reset()
    for _ in range(40):
        s.dump()
        s.delay(rng.randint(20, 800))
        s.press(rng.randint(60, 150))
        s.dump_and_wait()
        s.delay(rng.randint(200, 500))
    s.delay(300).stats()
    return s


def u_flood():
    s = Scenario("U_flood", "6.2.3 command stream without pauses (with and without DUMP)")
    s.boot().reset()
    # А: потік без довгої операції
    for _ in range(3):
        s.send("PING\n" * 40).delay(2000)
    s.stats().reset()
    # Б: той самий потік під час DUMP
    for _ in range(10):
        s.dump()
        s.delay(50)
        s.send("PING\n" * 40)
        s.dump_and_wait().delay(1500)
    s.stats()
    return s


def f_fault():
    s = Scenario("F_fault", "6.2.4 I2C device failure: NACK, timeout, recovery")
    s.boot().reset().delay(3000).stats()
    s.reset().cmd("FAULT 1").delay(1500).press(150).delay(1500).stats()
    s.reset().cmd("FAULT 2").delay(1500).press(200).delay(1500).stats()
    s.reset().cmd("FAULT 0").delay(500)
    for _ in range(4):
        s.tilt().delay(1500)
    s.stats()
    # ЛР4: у FreeRTOS при FAULT 2 задача imu займає CPU майже повністю, і STATS друкується
    # повільно (перший прогін не вклався в тайм-аут). Запас лише для тайм-ауту, сценарій той самий.
    s.extra_timeout_ms = 90000
    return s


def b_break():
    s = Scenario("B_break", "6.2.5 break point: IMU period and extra work per sample")
    s.boot().cmd("LOG 0").delay(100)   # без [LOG]: міряємо межу CPU, а не вплив блокувального логу
    for p in (5, 4, 3, 2, 1):
        s.cmd(f"PERIOD {p}").delay(100).reset().delay(8000).stats()
    s.cmd("PERIOD 5").delay(100)
    for b in (1000, 2000, 3000, 4000):
        s.cmd(f"BURN {b}").delay(100).reset().delay(8000).stats()
    s.cmd("BURN 0").cmd("LOG 1")
    return s


def v_capture():
    s = Scenario("V_capture", "VCD capture: reactions with and without DUMP")
    s.boot().reset().delay(1000)
    s.tilt().delay(1000)                      # рух у режимі LIVE: FR-10 без довгої операції
    s.press(150).delay(1000)                  # кнопка без довгої операції (LIVE -> HOLD)
    s.press(150).delay(1000)                  # HOLD -> LIVE
    s.dump().delay(300).press(400)            # натискання 400 мс усередині DUMP ~1,2 с - губиться
    s.delay(100).tilt().dump_and_wait(1600).delay(800)   # рух під час DUMP: реакція після DUMP
    s.press(150).delay(1000)
    s.stats()
    return s


def t_long(minutes):
    s = Scenario("T_long", f"6.2.6 long run S2 for {minutes} min")
    s.boot().reset().cmd("REC")
    for m in range(minutes):
        for i in range(20):
            s.tilt().delay(1500)
            if i == 7:
                s.press(150).delay(800).press(150).delay(550)
            else:
                s.delay(1500)
        if (m + 1) % 10 == 0:
            s.stats()   # без RESET: накопичувальні лічильники мають пережити переповнення часу
            s.cmd("MEM")
    s.cmd("STOP").delay(200).stats()
    return s


# ---- ЛР4: сценарії, специфічні для ОС (п. 7.2 методички; лише VARIANT=freertos) ----------

def o_inversion():
    s = Scenario("O_inversion", "7.2.1 priority inversion: bus mutex vs binary semaphore")
    s.boot().cmd("LOG 0").delay(100)
    # hk (пріоритет 1) тримає шину I2C 20 мс роботи CPU кожні 100 мс; imu (6) чекає шину;
    # hog (3) займає CPU 30 мс з паузами 2 мс.
    for title, cmds in (("base", ["HOLD 0", "HOG 0", "LOCK 0"]),
                        ("hold", ["HOLD 20", "HOG 0", "LOCK 0"]),
                        ("mutex", ["HOLD 20", "HOG 30", "LOCK 0"]),
                        ("sem", ["HOLD 20", "HOG 30", "LOCK 1"])):
        for c in cmds:
            s.cmd(c).delay(50)
        s.cmd(f"PING").delay(100).reset().delay(8000).stats()
    for c in ("HOG 0", "HOLD 0", "LOCK 0", "LOG 1"):
        s.cmd(c).delay(50)
    return s


def o_starve():
    s = Scenario("O_starve", "7.2.3 starvation: cmd (prio 5) busy-waits 3 s")
    s.boot().reset().delay(2000).cmd("STARVE 3000").delay(4000).stats()
    return s


def o_qflood():
    s = Scenario("O_qflood", "7.2.4 queue exhaustion: 20 events into log queue of 8")
    s.boot().reset().delay(1000).cmd("QFLOOD 20").delay(1500).stats()
    return s


def o_csw():
    s = Scenario("O_csw", "6.5 OS cost: context switch, tick, tasks, stacks, heap")
    s.boot().reset().delay(5000).cmd("CSW").delay(300).cmd("TASKS").delay(300)
    s.cmd("STACK").delay(300).cmd("HEAP").delay(200).stats()
    return s


def o_alloc():
    s = Scenario("O_alloc", "7.2.5 OS heap exhaustion at run time (heap_1)")
    s.boot().delay(500).cmd("HEAP").delay(200)
    for _ in range(6):
        s.cmd("ALLOC 128").delay(200)
    s.cmd("HEAP").delay(200).delay(1000)
    return s


def o_ovf():
    s = Scenario("O_ovf", "7.2.2 stack overflow of task cmd (run last: firmware stops)")
    # Переповнення поступово, кроком 40 байт: перше переповнення мале, тож хук встигає
    # спрацювати до того, як зіпсовано структури ядра сусідньої задачі. (Перший прогін з
    # OVF 2000 одразу руйнував TCB задачі imu, і Wokwi зупиняв МК на невирівняному читанні.)
    s.boot().delay(500).cmd("STACK").delay(300)
    for n in range(400, 1001, 40):
        s.cmd(f"OVF {n}").delay(150)
    s.delay(2000)
    return s


def o_pool():
    s = Scenario("O_pool", "LR5 9.3.5 event pool exhaustion: Q_NEW_X loses, Q_NEW -> Q_onError")
    # Пул подій QP - 16 блоків. ALLOC 15 лишає 1: Q_NEW_X із запасом 1 (подія кнопки для
    # журналу) уже не отримує блок - втрата з лічильником. Потім ALLOC 1 забирає останній, і
    # Q_NEW без запасу (HOG 0 -> подія CFG) зупиняє прошивку в Q_onError (модуль qf_dyn).
    s.boot().reset().delay(1000).cmd("QSTAT").delay(300).cmd("ALLOC 15").delay(300)
    s.press().delay(500).cmd("QSTAT").delay(300).cmd("ALLOC 1").delay(300).cmd("HOG 0").delay(1500)
    return s


def o_boot():
    s = Scenario("O_boot", "boot only (heap exhaustion at start: make RTOS_HEAP=...)")
    # Без очікування READY: при нестачі heap прошивка до READY не доходить.
    s.delay(3000)
    return s


def main():
    rng = random.Random(SEED)
    OUT.mkdir(exist_ok=True)
    scenarios = [s1_idle(), s2_nominal(rng), s3_worst(rng), l_longop(), e_events(rng),
                 u_flood(), f_fault(), b_break(), v_capture(), t_long(60),
                 o_inversion(), o_starve(), o_qflood(), o_csw(), o_alloc(), o_ovf(), o_boot(), o_pool()]
    manifest = {}
    for s in scenarios:
        (OUT / f"{s.name}.yaml").write_text(s.render(), encoding="utf-8")
        # Тайм-аут у часі симуляції: оцінка * 1,5 + 30 с запасу
        extra = getattr(s, "extra_timeout_ms", 0)
        manifest[s.name] = {"title": s.title, "est_ms": int(s.est_ms),
                            "timeout_ms": int(s.est_ms * 1.5) + 30000 + extra}
        print(f"{s.name:12s} ~{s.est_ms / 1000:7.1f} s  {s.title}")
    (OUT / "manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
                                       encoding="utf-8")


if __name__ == "__main__":
    main()
