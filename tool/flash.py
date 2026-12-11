#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""DeskClock firmware installer for the ESP32-C2 "Smart Weather Clock" cube.

Run it through the launcher next to this folder (Start-Windows.bat / start-mac-linux.sh),
or directly:  python flash.py            (menu)
              python flash.py --help     (command-line use)

Two ways to reach the clock's ESP32-C2:
  ttl     a 3.3 V USB-TTL (USB-UART) adapter: CH340, CP2102, FT232, ...
  bridge  an ESP32-C3 SuperMini running the DeskClock bridge firmware (firmware/bridge_c3_*.bin)

What was tested on real hardware, and so what this script does on purpose:
  * The clock has a 26 MHz crystal, so its ROM download mode talks at 74880 baud on the wire.
  * Writing uses the ROM loader (--no-stub) with compression (-z). The esptool "stub" times out
    when writing at this speed. Reading (backup) uses the stub, which works and is faster.
  * Through the bridge, esptool must run with -b 115200 --before no_reset --after no_reset:
    the bridge sets the wire speed itself, and DTR/RTS would reset the C3 instead of the clock.
"""
import argparse
import datetime
import glob
import hashlib
import locale
import os
import re
import subprocess
import sys
import time

ESPTOOL_PIN = "4.14.0"   # the version this was tested with (tool/requirements.txt)

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FW_DIR = os.path.join(ROOT, "firmware")
BACKUP_DIR = os.path.join(ROOT, "backups")

FLASH_SIZE = 4 * 1024 * 1024
TTL_BAUDS = (74880, 115200)      # 74880 first: the real speed of this clock's ROM
BRIDGE_HOST_BAUD = 115200        # what esptool is told; the bridge decides the wire speed

USB_HINTS = {                    # VID -> what it usually is
    0x303A: "ESP32-C3 (USB)",
    0x1A86: "CH340/CH343",
    0x10C4: "CP210x",
    0x0403: "FTDI",
    0x067B: "PL2303",
}

# ------------------------------------------------------------------ text (English / Korean)

LANG = "en"

T = {
    "title": ("DeskClock firmware installer", "DeskClock 펌웨어 설치 도구"),
    "missing_deps": ("Missing Python packages. Run:  python -m pip install -r tool/requirements.txt",
                     "필요한 파이썬 패키지가 없습니다. 실행:  python -m pip install -r tool/requirements.txt"),
    "no_fw": ("Firmware file not found in the 'firmware' folder. Extract the whole ZIP and try again.",
              "'firmware' 폴더에 펌웨어 파일이 없습니다. ZIP 전체를 압축 해제한 뒤 다시 실행하세요."),
    "hash_bad": ("{name} is damaged (checksum mismatch). Download the ZIP again.",
                 "{name} 파일이 손상되었습니다(체크섬 불일치). ZIP을 다시 받으세요."),
    "hash_ok": ("Firmware file check: OK", "펌웨어 파일 확인: 정상"),
    "pick_mode": ("How is the clock connected?", "시계를 무엇으로 연결했나요?"),
    "mode_ttl": ("USB-TTL adapter (CH340, CP2102, FT232 ...)", "USB-TTL 어댑터 (CH340, CP2102, FT232 등)"),
    "mode_bridge": ("ESP32-C3 SuperMini (bridge)", "ESP32-C3 SuperMini (브리지)"),
    "no_ports": ("No serial port found. Check the USB cable (it must carry data, not only charge) and the driver.",
                 "시리얼 포트가 없습니다. USB 케이블(충전 전용이 아닌 데이터 케이블)과 드라이버를 확인하세요."),
    "pick_port": ("Which port?", "어느 포트인가요?"),
    "rescan": ("Scan again", "다시 찾기"),
    "choice": ("Number", "번호"),
    "bad_choice": ("Please type one of the numbers.", "목록에 있는 번호를 입력하세요."),
    "menu": ("What do you want to do?", "무엇을 할까요?"),
    "m_install": ("Install DeskClock firmware (backs up the original first)",
                  "DeskClock 펌웨어 설치 (먼저 원본 백업)"),
    "m_backup": ("Back up the clock's current firmware only", "시계의 현재 펌웨어 백업만"),
    "m_restore": ("Restore a backup (go back to the original firmware)", "백업 복원 (원래 펌웨어로 되돌리기)"),
    "m_check": ("Check the connection only", "연결만 확인"),
    "m_bridge": ("Prepare an ESP32-C3 SuperMini as the bridge (one time)",
                 "ESP32-C3 SuperMini를 브리지로 만들기 (처음 한 번)"),
    "m_run": ("Restart the clock normally (bridge)", "시계를 평소처럼 재시작 (브리지)"),
    "m_quit": ("Quit", "끝내기"),
    "ttl_prepare": (
        "Put the clock in download mode:\n"
        "  1. Connect the clock's '9' pad to 'G' (GND) and keep it connected.\n"
        "  2. Power the clock up (or, if it is already on, touch 'E' to 'G' for a moment).\n"
        "  The screen stays dark in download mode. That is normal.",
        "시계를 다운로드 모드로 만드세요:\n"
        "  1. 시계의 '9' 패드를 'G'(GND)에 연결하고 그대로 두세요.\n"
        "  2. 시계 전원을 넣으세요 (이미 켜져 있으면 'E'를 'G'에 잠깐 댔다 떼세요).\n"
        "  다운로드 모드에서는 화면이 꺼져 있습니다. 정상입니다."),
    "ttl_reenter": (
        "The clock must be restarted into download mode once more:\n"
        "  keep '9' connected to 'G', then touch 'E' to 'G' for a moment\n"
        "  (or unplug the clock's power and plug it back in).",
        "시계를 다운로드 모드로 한 번 더 재시작해야 합니다:\n"
        "  '9'-'G' 연결은 그대로 두고 'E'를 'G'에 잠깐 댔다 떼세요\n"
        "  (또는 시계 전원을 뺐다가 다시 꽂으세요)."),
    "press_enter": ("Press Enter when ready...", "준비되면 Enter를 누르세요..."),
    "bridge_check": ("Looking for the bridge on {port} ...", "{port}에서 브리지를 찾는 중..."),
    "bridge_none": (
        "No answer from the DeskClock bridge on {port}.\n"
        "  - Is this the ESP32-C3's port?\n"
        "  - Does the C3 already have the bridge firmware? If not, choose 'Prepare an ESP32-C3 SuperMini'.\n"
        "  - Close any other program using the port (Arduino IDE, serial monitor ...).",
        "{port}에서 DeskClock 브리지가 응답하지 않습니다.\n"
        "  - ESP32-C3의 포트가 맞나요?\n"
        "  - C3에 브리지 펌웨어를 올렸나요? 아니라면 'ESP32-C3 SuperMini를 브리지로 만들기'를 고르세요.\n"
        "  - 포트를 쓰는 다른 프로그램(Arduino IDE, 시리얼 모니터 등)을 닫으세요."),
    "bridge_nosignal": (
        "The bridge does not hear the clock. Check the wires: G, 3V3, 9 -> GPIO6, E -> GPIO7, TX/RX -> GPIO20/21.",
        "브리지가 시계 신호를 받지 못합니다. 배선을 확인하세요: G, 3V3, 9 -> GPIO6, E -> GPIO7, TX/RX -> GPIO20/21."),
    "connecting": ("Connecting to the clock ...", "시계에 연결하는 중..."),
    "conn_fail": (
        "Could not talk to the clock.\n"
        "  - TX and RX crossed? Adapter TX -> clock RX, adapter RX -> clock TX.\n"
        "  - GND connected? Is the adapter set to 3.3 V?\n"
        "  - Was the clock restarted with '9' connected to 'G'?",
        "시계와 통신하지 못했습니다.\n"
        "  - TX/RX를 엇갈려 연결했나요? 어댑터 TX -> 시계 RX, 어댑터 RX -> 시계 TX\n"
        "  - GND를 연결했나요? 어댑터가 3.3V로 설정되어 있나요?\n"
        "  - '9'를 'G'에 연결한 채로 시계를 재시작했나요?"),
    "port_busy": ("The port is busy or cannot be opened. Close other programs that use it (Arduino IDE, serial monitor, Cura ...) and try again.",
                  "포트가 사용 중이거나 열 수 없습니다. 포트를 쓰는 다른 프로그램(Arduino IDE, 시리얼 모니터 등)을 닫고 다시 시도하세요."),
    "chip_ok": ("Found: {chip}, flash {flash}, MAC {mac}", "찾음: {chip}, 플래시 {flash}, MAC {mac}"),
    "chip_wrong": ("This is not the clock this firmware is for (needs ESP32-C2 with 4MB flash, found {chip} / {flash}). Stopped, nothing was written.",
                   "이 펌웨어용 시계가 아닙니다 (ESP32-C2 + 4MB 플래시가 필요한데 {chip} / {flash} 입니다). 아무것도 쓰지 않고 멈춥니다."),
    "backup_start": ("Backing up the whole 4MB flash. This takes about 10 minutes - do not unplug anything.",
                     "4MB 플래시 전체를 백업합니다. 약 10분 걸립니다. 선을 건드리지 마세요."),
    "backup_done": ("Backup saved: {path}\nKeep this file! It is the only way back to the original firmware.",
                    "백업 저장 완료: {path}\n이 파일을 꼭 보관하세요! 원래 펌웨어로 돌아가는 유일한 방법입니다."),
    "backup_bad": ("The backup file is incomplete ({size} bytes). Try the backup again.",
                   "백업 파일이 불완전합니다({size} 바이트). 백업을 다시 해 주세요."),
    "backup_fail": ("The backup failed. Nothing was written to the clock: check the wires and try again.",
                    "백업에 실패했습니다. 시계에는 아무것도 쓰지 않았습니다. 배선을 확인하고 다시 시도하세요."),
    "backup_exists": ("A backup of this clock already exists: {path}", "이 시계의 백업이 이미 있습니다: {path}"),
    "backup_again": ("Make another backup anyway?", "그래도 백업을 한 번 더 할까요?"),
    "ask_backup": ("No backup of this clock was found. Back up the original firmware first? (strongly recommended)",
                   "이 시계의 백업이 없습니다. 먼저 원본 펌웨어를 백업할까요? (강력 권장)"),
    "no_backup_warn": ("Without a backup you can never go back to the original firmware. Continue without a backup?",
                       "백업이 없으면 원래 펌웨어로 영영 되돌릴 수 없습니다. 백업 없이 계속할까요?"),
    "yes_no": (" [y/n]: ", " [y/n]: "),
    "write_start": ("Writing {name} ({secs}). Do not unplug anything.", "{name} 쓰는 중 ({secs}). 선을 건드리지 마세요."),
    "install_time": ("about 3 minutes", "약 3분"),
    "restore_time": ("about 5-6 minutes", "약 5~6분"),
    "write_fail": ("Writing failed. The clock is not broken: fix the connection and run the same step again.",
                   "쓰기에 실패했습니다. 시계가 고장 난 것은 아닙니다. 연결을 확인하고 같은 작업을 다시 하세요."),
    "install_done_bridge": (
        "Done! The clock is restarting with the new firmware - you should see a face and a clock.\n"
        "Then unplug the ESP32-C3, close the case and power the clock from its own USB-C.",
        "완료! 시계가 새 펌웨어로 재시작합니다. 얼굴과 시계가 보이면 성공입니다.\n"
        "그다음 ESP32-C3를 분리하고 케이스를 닫은 뒤 시계 자체 USB-C로 전원을 넣으세요."),
    "install_done_ttl": (
        "Done! Now remove the '9'-'G' jumper, disconnect the adapter,\n"
        "and power the clock from its own USB-C. You should see a face and a clock.",
        "완료! 이제 '9'-'G' 점퍼를 떼고 어댑터를 분리한 뒤\n"
        "시계 자체 USB-C로 전원을 넣으세요. 얼굴과 시계가 보이면 성공입니다."),
    "restore_done": ("Restored. Restart the clock normally (remove '9'-'G' and power-cycle, or use 'Restart the clock' with the bridge).",
                     "복원 완료. 시계를 평소처럼 재시작하세요 ('9'-'G'를 떼고 전원을 껐다 켜거나, 브리지라면 '시계 재시작')."),
    "pick_backup": ("Which backup?", "어떤 백업을 복원할까요?"),
    "other_file": ("Another file (type or drag in its path)", "다른 파일 (경로를 입력하거나 끌어다 놓기)"),
    "path_prompt": ("File path: ", "파일 경로: "),
    "not_file": ("File not found: {path}", "파일이 없습니다: {path}"),
    "restore_size": ("This file is {size} bytes, not a full 4MB backup. Write it to address 0 anyway?",
                     "이 파일은 {size} 바이트로, 4MB 전체 백업이 아닙니다. 그래도 0번지에 쓸까요?"),
    "c3_prepare": (
        "Connect ONLY the ESP32-C3 SuperMini to the computer with a USB-C data cable (nothing else wired to it yet).",
        "ESP32-C3 SuperMini만 USB-C 데이터 케이블로 컴퓨터에 연결하세요 (아직 다른 선은 연결하지 마세요)."),
    "c3_writing": ("Writing the bridge firmware to the ESP32-C3 ...", "ESP32-C3에 브리지 펌웨어를 쓰는 중..."),
    "c3_fail": (
        "Could not write to the ESP32-C3. Put it in download mode by hand and try again:\n"
        "  hold the BOOT button, press and release RESET (RST), then release BOOT.",
        "ESP32-C3에 쓰지 못했습니다. 손으로 다운로드 모드로 만든 뒤 다시 시도하세요:\n"
        "  BOOT 버튼을 누른 채로 RESET(RST)을 눌렀다 떼고, 그다음 BOOT를 떼세요."),
    "c3_done": (
        "The ESP32-C3 is now a DeskClock bridge. If you used the BOOT button, unplug and replug the C3 once.\n"
        "Next: unplug it, wire it to the clock (see the guide), plug it back in, and choose 'ESP32-C3 SuperMini'.",
        "이제 ESP32-C3가 DeskClock 브리지가 되었습니다. BOOT 버튼을 썼다면 C3를 한 번 뺐다 다시 꽂으세요.\n"
        "다음: C3를 뺀 뒤 시계와 배선하고(가이드 참고) 다시 꽂은 다음 'ESP32-C3 SuperMini'를 고르세요."),
    "bye": ("Bye!", "종료합니다."),
    "esptool_old": ("Warning: esptool {have} is installed; this tool was tested with {want}.",
                    "주의: esptool {have} 버전이 설치되어 있습니다. 이 도구는 {want} 버전으로 테스트했습니다."),
    "interrupted": ("Stopped by the user.", "사용자가 중단했습니다."),
    "baud_try": ("Trying {baud} baud ...", "{baud} 속도로 시도 중..."),
}


def tr(key, **kw):
    s = T[key][1 if LANG == "ko" else 0]
    return s.format(**kw) if kw else s


def detect_lang():
    if sys.platform == "win32":
        try:
            import ctypes
            if ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF == 0x12:   # LANG_KOREAN
                return "ko"
        except Exception:
            pass
    for v in (os.environ.get("LC_ALL"), os.environ.get("LC_MESSAGES"), os.environ.get("LANG")):
        if v:
            return "ko" if v.lower().startswith("ko") else "en"
    try:
        loc = locale.getlocale()[0] or ""
        if loc.lower().startswith("ko"):
            return "ko"
    except Exception:
        pass
    return "en"


# ------------------------------------------------------------------ small helpers

def say(msg=""):
    print(msg, flush=True)


def headline(msg):
    say()
    say("=" * 64)
    say(msg)
    say("=" * 64)


def ask_yes(question, default=True):
    while True:
        a = input(question + tr("yes_no")).strip().lower()
        if not a:
            return default
        if a in ("y", "yes", "ㅛ", "예", "네", "응"):
            return True
        if a in ("n", "no", "ㅜ", "아니오", "아니요"):
            return False


def choose(question, options):
    """options: list of labels. Returns the index."""
    say()
    say(question)
    for i, label in enumerate(options, 1):
        say("  %d) %s" % (i, label))
    while True:
        a = input("%s: " % tr("choice")).strip()
        if a.isdigit() and 1 <= int(a) <= len(options):
            return int(a) - 1
        say(tr("bad_choice"))


def pause(msg_key):
    say()
    say(tr(msg_key))
    input(tr("press_enter"))


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def find_firmware(prefix):
    files = sorted(glob.glob(os.path.join(FW_DIR, prefix + "*.bin")))
    if not files:
        sys.exit(tr("no_fw"))
    return files[-1]


def check_hash(path):
    sums = os.path.join(FW_DIR, "SHA256SUMS.txt")
    if not os.path.exists(sums):
        return
    name = os.path.basename(path)
    with open(sums, encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if len(parts) == 2 and parts[1].lstrip("*") == name:
                if parts[0].lower() != sha256(path):
                    sys.exit(tr("hash_bad", name=name))
                say(tr("hash_ok"))
                return


# ------------------------------------------------------------------ esptool

def esptool_version():
    import esptool
    return getattr(esptool, "__version__", "0")


def esptool_cmd(args):
    """Run esptool with v4-style arguments, translated for esptool v5+ if that is installed."""
    if int(esptool_version().split(".")[0]) >= 5:
        new = []
        for a in args:
            if a in ("write_flash", "read_flash", "flash_id", "verify_flash", "merge_bin", "erase_flash"):
                a = a.replace("_", "-")
            elif a in ("no_reset", "default_reset", "hard_reset"):
                a = a.replace("_", "-")
            elif a.startswith("--") and "_" in a:
                a = a.replace("_", "-")
            new.append(a)
        args = new
    return [sys.executable, "-m", "esptool"] + args


def run_esptool(args, capture=False):
    """Returns (ok, output). With capture the output is also shown."""
    cmd = esptool_cmd(args)
    if not capture:
        return subprocess.call(cmd) == 0, ""
    env = dict(os.environ, PYTHONIOENCODING="utf-8")   # pipe would otherwise be the ANSI code page
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                         universal_newlines=True, encoding="utf-8", errors="replace")
    out = []
    for line in p.stdout:
        out.append(line)
        sys.stdout.write(line)
        sys.stdout.flush()
    p.wait()
    return p.returncode == 0, "".join(out)


def port_busy(output):
    o = output.lower()
    return ("could not open port" in o or "access is denied" in o or "permissionerror" in o
            or "resource busy" in o or "permission denied" in o)


# ------------------------------------------------------------------ serial ports

def list_ports():
    from serial.tools import list_ports as lp
    ports = []
    for p in sorted(lp.comports(), key=lambda p: p.device):
        if sys.platform == "darwin" and p.device.startswith("/dev/tty."):
            continue          # on macOS use the /dev/cu.* twin
        if p.vid is None and sys.platform != "win32" and "ttyS" in p.device:
            continue          # built-in legacy serial ports on Linux
        ports.append(p)
    return ports


def pick_port(mode, given=None):
    if given:
        return given
    while True:
        ports = list_ports()
        if not ports:
            say(tr("no_ports"))
            input(tr("press_enter"))
            continue
        want_c3 = mode == "bridge"
        labels = []
        for p in ports:
            hint = USB_HINTS.get(p.vid, "")
            star = ""
            if p.vid is not None and (p.vid == 0x303A) == want_c3 and (want_c3 or p.vid in USB_HINTS):
                star = "  <=="
            labels.append("%s  %s %s%s" % (p.device, p.description or "", ("(%s)" % hint) if hint else "", star))
        labels.append(tr("rescan"))
        i = choose(tr("pick_port"), labels)
        if i < len(ports):
            return ports[i].device


# ------------------------------------------------------------------ the bridge (ESP32-C3)

def bridge_send(port_name, cmd, wait=2.5):
    import serial
    port = serial.Serial()
    port.port = port_name
    port.baudrate = 115200
    port.timeout = 0.3
    port.dtr = False          # on the C3's own USB, DTR/RTS reset the C3 itself
    port.rts = False
    port.open()
    try:
        time.sleep(0.2)
        port.reset_input_buffer()
        port.write(("@@bridge:%s@@" % cmd).encode())
        port.flush()
        end = time.time() + wait
        data = b""
        while time.time() < end:
            data += port.read(512)
        return data.decode("ascii", "replace")
    finally:
        port.close()


def bridge_download(port):
    """Restart the clock into download mode through the bridge. False if the bridge is not there."""
    say(tr("bridge_check", port=port))
    try:
        bridge_send(port, "baud=74880", 0.5)
        reply = bridge_send(port, "download")
    except Exception as e:
        say(str(e))
        say(tr("port_busy"))
        return False
    for line in reply.splitlines():
        if "[bridge]" in line:
            say("  " + line.strip())
    if "[bridge]" not in reply:
        say(tr("bridge_none", port=port))
        return False
    if "no signal" in reply:
        say(tr("bridge_nosignal"))
        return False
    return True


def bridge_run(port):
    try:
        bridge_send(port, "baud=74880", 0.5)
        reply = bridge_send(port, "run", 0.5)
        for line in reply.splitlines():
            if "[bridge]" in line:
                say("  " + line.strip())
    except Exception as e:
        say(str(e))


# ------------------------------------------------------------------ the clock

class Clock:
    def __init__(self, mode, port):
        self.mode = mode
        self.port = port
        self.baud = TTL_BAUDS[0] if mode == "ttl" else BRIDGE_HOST_BAUD
        self.rom_ready = False    # chip sits in the ROM loader (not the stub), no restart needed
        self.mac = None

    def base(self, baud=None):
        return ["--chip", "esp32c2", "-p", self.port, "-b", str(baud or self.baud),
                "--before", "no_reset", "--after", "no_reset"]

    def prepare(self):
        """Make sure the clock is freshly in the ROM download mode."""
        if self.rom_ready:
            return True
        if self.mode == "bridge":
            return bridge_download(self.port)
        pause("ttl_reenter")
        return True

    def identify(self, first=False):
        """flash_id through the ROM loader. Checks it is an ESP32-C2 with 4MB flash."""
        if first and self.mode == "ttl":
            pause("ttl_prepare")
        elif not self.prepare():
            return False
        say(tr("connecting"))
        bauds = TTL_BAUDS if self.mode == "ttl" else (BRIDGE_HOST_BAUD,)
        out = ""
        for baud in bauds:
            if self.mode == "ttl":
                say(tr("baud_try", baud=baud))
            ok, out = run_esptool(self.base(baud) + ["--no-stub", "flash_id"], capture=True)
            if ok:
                self.baud = baud
                break
            if port_busy(out):
                say(tr("port_busy"))
                return False
        else:
            say()
            say(tr("conn_fail"))
            return False
        chip = re.search(r"Chip is ([^\r\n]+)", out) or re.search(r"Chip type:\s*([^\r\n]+)", out)
        flash = re.search(r"Detected flash size:\s*(\S+)", out) or re.search(r"Flash size:\s*(\S+)", out)
        mac = re.search(r"MAC:\s*([0-9a-fA-F:]{17})", out)
        chip = chip.group(1).strip() if chip else "?"
        flash = flash.group(1).strip() if flash else "?"
        self.mac = mac.group(1).lower() if mac else None
        say()
        say(tr("chip_ok", chip=chip, flash=flash, mac=self.mac or "?"))
        if "ESP32-C2" not in chip.upper() or flash.upper() != "4MB":
            say(tr("chip_wrong", chip=chip, flash=flash))
            return False
        self.rom_ready = True          # --no-stub + no_reset: still in the ROM loader
        return True

    def backups(self):
        if not os.path.isdir(BACKUP_DIR):
            return []
        files = sorted(glob.glob(os.path.join(BACKUP_DIR, "*.bin")))
        if self.mac:
            tag = self.mac.replace(":", "")
            mine = [f for f in files if tag in os.path.basename(f)]
            return mine
        return files

    def backup(self):
        os.makedirs(BACKUP_DIR, exist_ok=True)
        tag = (self.mac or "unknown").replace(":", "")
        name = "backup_%s_%s.bin" % (tag, datetime.datetime.now().strftime("%Y%m%d-%H%M"))
        path = os.path.join(BACKUP_DIR, name)
        if not self.prepare():
            return None
        headline(tr("backup_start"))
        ok, _ = run_esptool(self.base() + ["read_flash", "0", "ALL", path])
        self.rom_ready = False         # the stub is running now: restart before the next step
        if not ok or not os.path.exists(path):
            say()
            say(tr("backup_fail"))
            return None
        size = os.path.getsize(path)
        if size != FLASH_SIZE:
            say(tr("backup_bad", size=size))
            return None
        headline(tr("backup_done", path=path))
        return path

    def write(self, path, at="0x0", secs_key="install_time"):
        if not self.prepare():
            return False
        headline(tr("write_start", name=os.path.basename(path), secs=tr(secs_key)))
        # Not captured: esptool only draws its one-line progress bar on a real console.
        ok, _ = run_esptool(self.base() + ["--no-stub", "write_flash", "-z", at, path])
        self.rom_ready = False
        if not ok:
            say()
            say(tr("write_fail"))
            say(tr("port_busy"))
            return False
        return True

    def restart(self):
        if self.mode == "bridge":
            bridge_run(self.port)


# ------------------------------------------------------------------ actions

def act_install(clock, fw):
    if not clock.identify(first=True):
        return
    existing = clock.backups()
    if existing:
        say(tr("backup_exists", path=existing[-1]))
        if ask_yes(tr("backup_again"), default=False):
            if not clock.backup():
                return
    else:
        if ask_yes(tr("ask_backup"), default=True):
            if not clock.backup():
                return
        elif not ask_yes(tr("no_backup_warn"), default=False):
            return
    if not clock.write(fw):
        return
    clock.restart()
    headline(tr("install_done_bridge" if clock.mode == "bridge" else "install_done_ttl"))


def act_backup(clock):
    if not clock.identify(first=True):
        return
    clock.backup()


def act_restore(clock, path=None):
    if not path:
        files = sorted(glob.glob(os.path.join(BACKUP_DIR, "*.bin"))) if os.path.isdir(BACKUP_DIR) else []
        labels = [os.path.basename(f) for f in files] + [tr("other_file")]
        i = choose(tr("pick_backup"), labels)
        if i < len(files):
            path = files[i]
        else:
            path = input(tr("path_prompt")).strip().strip('"').strip("'")
    if not os.path.isfile(path):
        say(tr("not_file", path=path))
        return
    size = os.path.getsize(path)
    if size != FLASH_SIZE and not ask_yes(tr("restore_size", size=size), default=False):
        return
    if not clock.identify(first=True):
        return
    if clock.write(path, secs_key="restore_time"):
        clock.restart()
        headline(tr("restore_done"))


def act_check(clock):
    if clock.identify(first=True):
        clock.restart()


def act_bridge_setup(port, bridge_fw):
    say()
    say(tr("c3_prepare"))
    input(tr("press_enter"))
    port = pick_port("bridge", port)
    say(tr("c3_writing"))
    ok, out = run_esptool(["--chip", "esp32c3", "-p", port, "-b", "460800",
                           "--before", "default_reset", "--after", "hard_reset",
                           "write_flash", "0x0", bridge_fw], capture=True)
    if not ok:
        say()
        say(tr("port_busy") if port_busy(out) else tr("c3_fail"))
        return
    headline(tr("c3_done"))


# ------------------------------------------------------------------ main

def main():
    global LANG
    ap = argparse.ArgumentParser(description="DeskClock firmware installer (ESP32-C2 clock)")
    ap.add_argument("action", nargs="?", choices=["install", "backup", "restore", "check", "bridge-setup"],
                    help="what to do (default: show a menu)")
    ap.add_argument("file", nargs="?", help="backup file for 'restore'")
    ap.add_argument("--mode", choices=["ttl", "bridge"], help="ttl = USB-TTL adapter, bridge = ESP32-C3 SuperMini")
    ap.add_argument("--port", help="serial port, e.g. COM5 or /dev/ttyUSB0")
    ap.add_argument("--lang", choices=["en", "ko"], help="language of the messages")
    args = ap.parse_args()

    LANG = args.lang or detect_lang()
    try:
        sys.stdout.reconfigure(errors="replace")
    except Exception:
        pass

    try:
        import serial  # noqa: F401
        import esptool  # noqa: F401
    except ImportError:
        sys.exit(tr("missing_deps"))
    if esptool_version() != ESPTOOL_PIN:
        say(tr("esptool_old", have=esptool_version(), want=ESPTOOL_PIN))

    headline(tr("title"))
    clock_fw = find_firmware("deskclock_c2_")
    bridge_fw = find_firmware("bridge_c3_")
    say("  " + os.path.basename(clock_fw))
    check_hash(clock_fw)
    check_hash(bridge_fw)

    try:
        if args.action == "bridge-setup":
            act_bridge_setup(args.port, bridge_fw)
            return
        if args.action:
            mode = args.mode or ["ttl", "bridge"][choose(tr("pick_mode"), [tr("mode_ttl"), tr("mode_bridge")])]
            clock = Clock(mode, pick_port(mode, args.port))
            if args.action == "install":
                act_install(clock, clock_fw)
            elif args.action == "backup":
                act_backup(clock)
            elif args.action == "restore":
                act_restore(clock, args.file)
            elif args.action == "check":
                act_check(clock)
            return

        # menu
        mode = args.mode
        while mode is None:
            i = choose(tr("pick_mode"), [tr("mode_ttl"), tr("mode_bridge"), tr("m_bridge"), tr("m_quit")])
            if i == 2:
                act_bridge_setup(args.port, bridge_fw)
                continue
            if i == 3:
                return
            mode = ["ttl", "bridge"][i]
        clock = Clock(mode, pick_port(mode, args.port))
        while True:
            items = [("install", tr("m_install")), ("backup", tr("m_backup")),
                     ("restore", tr("m_restore")), ("check", tr("m_check"))]
            if mode == "bridge":
                items.append(("run", tr("m_run")))
            items.append(("quit", tr("m_quit")))
            what = items[choose(tr("menu"), [label for _, label in items])][0]
            clock.rom_ready = False      # every menu action starts from a fresh download mode
            if what == "install":
                act_install(clock, clock_fw)
            elif what == "backup":
                act_backup(clock)
            elif what == "restore":
                act_restore(clock)
            elif what == "check":
                act_check(clock)
            elif what == "run":
                bridge_run(clock.port)
            else:
                say(tr("bye"))
                return
    except (KeyboardInterrupt, EOFError):
        say()
        say(tr("interrupted"))


if __name__ == "__main__":
    main()
