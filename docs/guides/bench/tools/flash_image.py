r"""Serial-flash ONE factory image through the jig's shared pipeline (RECOVERY_REFLASH), Wi-Fi NVS preserved in RAM,
and/or power the board and capture its console.

Same flash route as `ota_bench.py recover` (bench/recovery.py) but for any factory.bin, not only dist/<brand>'s official one.
Run with the jig's venv from the jig repo (close the workstation and esptool first):

  flash + capture 6 min:  host\.venv\Scripts\python.exe flash_image.py --image <factory.bin> --protocol HISENSE --capture-s 360 --log out.log
  capture only (no flash): host\.venv\Scripts\python.exe flash_image.py --protocol HISENSE --capture-s 360 --log out.log

Why the capture lives here: the flash teardown leaves the rail OFF, `record` is passive (it never powers the board), and a rail switched
on with nothing reading CDC0 is dropped by the jig watchdog. This process powers the rail on and keeps reading CDC0 until it ends,
then powers the rail OFF. Never touches factory_data (0x3FF000).
"""
import argparse
import asyncio
import sys
import time
from pathlib import Path

from jig_host.client import JigClient
from jig_host.discovery.port_scanner import JigPortScanner
from jig_host.pipeline.engine import PIPELINE_CATALOG, PipelineEngine
from jig_host.pipeline.headless import build_headless_context


async def flash(client, image: Path, protocol: str) -> bool:
    ctx, banner = build_headless_context(
        client, protocol=protocol, chip="esp32", fw_path=str(image), baudrate=921600,
        offset="0x0", preserve_nvs=True, on_log=lambda line: None)
    ok = await asyncio.wait_for(PipelineEngine.run(PIPELINE_CATALOG["RECOVERY_REFLASH"], ctx), 600)
    wifi = ctx.shared_data.get("nvs_wifi_bytes") or b""
    print(f"FLASH ok={ok} detail={getattr(banner, 'text', '')!r} wifi_nvs_bytes={len(wifi)}", flush=True)
    return bool(ok)


async def capture(client, seconds: float, log: Path, cycle_at: float = 0.0) -> int:
    lines = 0
    t0 = time.monotonic()
    with log.open("w", encoding="utf-8", newline="\n") as out:
        def on_line(line: str, t_mono: float = 0.0) -> None:
            nonlocal lines
            lines += 1
            out.write(f"[+{time.monotonic() - t0:08.3f}] {line.rstrip()}\n")
            out.flush()
        client.dut_monitor.on_line = on_line
        if not await client.power_on():
            print("CAPTURE power_on failed", flush=True)
            return 0
        print(f"CAPTURE rail on, reading console for {seconds:.0f} s -> {log}", flush=True)
        if cycle_at and cycle_at < seconds:
            await asyncio.sleep(cycle_at)
            print("CAPTURE power cycle: rail OFF 5 s, then ON", flush=True)
            on_line("[POWER-CYCLE] rail off")
            await client.power_off()
            await asyncio.sleep(5)
            on_line("[POWER-CYCLE] rail on")
            await client.power_on()
            await asyncio.sleep(seconds - cycle_at - 5)
        else:
            await asyncio.sleep(seconds)
        await client.power_off()
    print(f"CAPTURE done lines={lines} rail off", flush=True)
    return lines


async def main(args) -> int:
    info = JigPortScanner.find_single_jig()
    if info is None or not info.is_complete:
        print("jig not found")
        return 3
    client = JigClient()
    if not await client.connect(device_info=info):
        print("jig connect failed (close the workstation / esptool)")
        return 3
    try:
        if args.image:
            if not Path(args.image).is_file():
                print(f"missing image {args.image}")
                return 3
            if not await flash(client, Path(args.image), args.protocol):
                return 1
        if args.capture_s:
            return 0 if await capture(client, args.capture_s, Path(args.log), args.power_cycle_at) else 1
        return 0
    finally:
        await client.disconnect()


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", help="factory.bin to flash at 0x0 (omit to only capture)")
    ap.add_argument("--protocol", default="HISENSE", type=str.upper)
    ap.add_argument("--capture-s", type=float, default=0.0)
    ap.add_argument("--power-cycle-at", type=float, default=0.0, help="seconds into the capture: rail off 5 s, then on again")
    ap.add_argument("--log", default="capture.log")
    sys.exit(asyncio.run(main(ap.parse_args())))
