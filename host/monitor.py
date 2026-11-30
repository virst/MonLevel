#!/usr/bin/env python3
"""Отправляет реальную загрузку CPU и RAM с ПК на Arduino по USB-Serial.

Один и тот же скрипт работает на Windows, Linux и macOS:
  * psutil считает нагрузку одинаково на всех ОС (100 % = все ядра, для RAM —
    как в Диспетчере задач: (total - available) / total);
  * pyserial сам находит порт по VID:PID (COM5, /dev/ttyACM0, /dev/ttyUSB0);
  * весь вывод — ASCII, поэтому кодировка консоли не важна.

Протокол: строка "cpu=<процент> ram=<процент> ram_total=<ГиБ>\n"
каждые 1/rate секунд. Прошивка показывает CPU и RAM одновременно
на двух экранах, поэтому скрипт перезапускать не нужно.

Примеры:
    python monitor.py                 # порт ищется автоматически
    python monitor.py --port COM5     # Windows
    python monitor.py --port /dev/ttyUSB0
    python monitor.py --list          # показать найденные порты
"""

from __future__ import annotations

import argparse
import sys
import time

try:
    import psutil
    import serial
    import serial.tools.list_ports
    _IMPORT_ERROR = None
except ImportError as exc:  # подсказка вместо трейсбека (проверим в main)
    _IMPORT_ERROR = exc

LINK_BAUD = 115200
RESET_DELAY = 2.0  # Arduino Uno/Nano перезагружается при открытии порта
DEFAULT_RATE = 7.0

ARDUINO_VID = 0x2341
KNOWN_VID_PID = {
    (0x2341, 0x0043),  # Uno R3
    (0x2341, 0x0001),  # Uno R3 (старый PID)
    (0x2341, 0x0243),  # Uno R3 SMD
    (0x1A86, 0x7523),  # CH340 (клоны Uno/Nano)
    (0x1A86, 0x5523),  # CH341
    (0x0403, 0x6001),  # FTDI FT232
    (0x10C4, 0xEA60),  # CP210x
}


def log(msg: str) -> None:
    print(time.strftime("[%H:%M:%S]"), msg, flush=True)


def all_ports() -> list[str]:
    """Список портов; описания приводим к ASCII (в консоли бывает cp1251/cp866)."""
    result = []
    for p in serial.tools.list_ports.comports():
        desc = p.description if p.description.isascii() else "unknown"
        result.append(f"{p.device}  ({desc})")
    return result


def find_port() -> str | None:
    """Ищет Arduino по VID:PID — не зависит от имени порта в ОС."""
    for p in serial.tools.list_ports.comports():
        if p.vid is None:  # /dev/ttyS* и прочие не-USB порты
            continue
        if p.vid == ARDUINO_VID or (p.vid, p.pid) in KNOWN_VID_PID:
            return p.device
    return None


def port_help() -> str:
    lines = ["available ports:"]
    ports = all_ports()
    lines.extend("    " + p for p in ports)
    if not ports:
        lines.append("    (none)")
    if sys.platform.startswith("linux"):
        lines.append(
            "no access? add yourself to the serial group and re-login:\n"
            "    sudo usermod -aG dialout $USER   (Debian/Ubuntu)\n"
            "    sudo usermod -aG uucp $USER      (Arch)"
        )
    lines.append("or pass --port explicitly.")
    return "\n".join(lines)


def run(port_arg: str, rate: float) -> None:
    psutil.cpu_percent(interval=None)  # прогрев: первый вызов всегда 0.0
    ram_total_gb = psutil.virtual_memory().total / (1024 ** 3)

    if port_arg != "auto":
        log(f"port: {port_arg}")
    else:
        log("port: auto-detect")

    while True:
        port = port_arg if port_arg != "auto" else find_port()
        if port is None:
            log("Arduino not found, retrying in 2 s\n" + port_help())
            time.sleep(2.0)
            continue

        try:
            with serial.Serial(port, LINK_BAUD, timeout=1, write_timeout=1) as ser:
                log(f"connected: {port} @ {LINK_BAUD}")
                time.sleep(RESET_DELAY)  # ждём загрузчик после автосброса
                next_t = time.monotonic()

                while True:
                    cpu = psutil.cpu_percent(interval=None)
                    ram = psutil.virtual_memory().percent
                    line = f"cpu={cpu:.1f} ram={ram:.1f} ram_total={ram_total_gb:.1f}\n"
                    ser.write(line.encode("ascii"))

                    next_t += 1.0 / rate
                    delay = next_t - time.monotonic()
                    if delay > 0:
                        time.sleep(delay)
                    else:
                        next_t = time.monotonic()
        except (serial.SerialException, OSError) as exc:
            log(f"link lost: {exc}")
            time.sleep(2.0)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Stream real CPU and RAM load from this PC to an Arduino gauge."
    )
    parser.add_argument(
        "--port",
        default="auto",
        help="serial port, e.g. COM5 or /dev/ttyUSB0 (default: auto)",
    )
    parser.add_argument(
        "--rate",
        type=float,
        default=DEFAULT_RATE,
        help=f"updates per second (default: {DEFAULT_RATE})",
    )
    parser.add_argument("--list", action="store_true", help="list serial ports and exit")
    args = parser.parse_args()

    if _IMPORT_ERROR is not None:
        print(
            "missing dependency: {}. Install with:\n"
            "    python -m pip install -r requirements.txt".format(_IMPORT_ERROR.name),
            file=sys.stderr,
        )
        return 1

    if args.list:
        print("\n".join(all_ports()) or "(none)")
        return 0

    if args.rate <= 0:
        parser.error("--rate must be positive")

    try:
        run(args.port, args.rate)
    except KeyboardInterrupt:
        print()
        log("stopped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
