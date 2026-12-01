"""OpenHVAC Out-of-Band Diagnostic Link & Live Bus Sniffer Client.

Zero-dependency terminal client that connects directly to OpenHVAC hardware
diagnostic port (default: 8888) with unbuffered real-time ANSI-colorized streaming.
Includes automatic heartbeat keep-alive to maintain persistent diagnostic sessions
and graceful socket termination on Ctrl+C / quit.
"""

import select
import socket
import sys
import time
from typing import Optional

from .colors import (
    Colors,
    log_error,
    log_info,
    log_warn,
)


def colorize_frame_line(line: str) -> str:
    """Colorizes live bus sniffer frames for rapid visual inspection."""
    if "TX ->" in line:
        line = line.replace("TX ->", f"{Colors.YELLOW}{Colors.BOLD}TX ->{Colors.RESET}")
    elif "RX <-" in line:
        line = line.replace("RX <-", f"{Colors.CYAN}{Colors.BOLD}RX <-{Colors.RESET}")
    
    if "--- LIVE BUS SNIFFER ACTIVE" in line:
        line = f"{Colors.GREEN}{Colors.BOLD}{line}{Colors.RESET}"
    elif "--- BOOT HVAC LOG CAPTURE" in line:
        line = f"{Colors.CYAN}{Colors.BOLD}{line}{Colors.RESET}"
    elif "NOTICE: BENCH PROTOTYPE MODE" in line:
        line = f"{Colors.YELLOW}{Colors.BOLD}{line}{Colors.RESET}"
    elif "Diagnostic session timeout" in line:
        line = f"{Colors.RED}{line}{Colors.RESET}"
    elif "[SYS-HEALTH]" in line:
        line = line.replace("[SYS-HEALTH]", f"{Colors.CYAN}{Colors.BOLD}[SYS-HEALTH]{Colors.RESET}")
    elif "[OPENHVAC:BOOT]" in line:
        line = f"{Colors.YELLOW}{Colors.BOLD}{line}{Colors.RESET}"
    elif "[OPENHVAC:WIFI_ONLINE]" in line:
        line = f"{Colors.GREEN}{Colors.BOLD}{line}{Colors.RESET}"
    elif "[OPENHVAC:HVAC_ONLINE]" in line:
        line = f"{Colors.GREEN}{Colors.BOLD}{line}{Colors.RESET}"
    elif any(tag in line for tag in ("[OPENHVAC:TRIAL]", "[OPENHVAC:COMMIT]", "[OPENHVAC:ROLLBACK]",
                                     "[OPENHVAC:CHANGE]", "[OPENHVAC:SWAP]", "[OPENHVAC:OTA]",
                                     "[OPENHVAC:RECOVERY]")):
        # Lifecycle tokens (lifecycle_tokens.h): rollbacks and failures stand out, the rest is informational.
        failing = ("[OPENHVAC:ROLLBACK]" in line or "state=failed" in line or "state=refused" in line
                   or "state=rejected" in line)
        line = f"{Colors.RED if failing else Colors.GREEN}{Colors.BOLD}{line}{Colors.RESET}"
    elif "[OPENHVAC:DEBUG]" in line:
        line = f"{Colors.MAGENTA}{Colors.BOLD}{line}{Colors.RESET}"
    elif "[HVAC-STATE]" in line:
        line = line.replace("[HVAC-STATE]", f"{Colors.MAGENTA}{Colors.BOLD}[HVAC-STATE]{Colors.RESET}")
    elif "[HVAC-LIB]" in line:
        line = line.replace("[HVAC-LIB]", f"{Colors.BLUE}{Colors.BOLD}[HVAC-LIB]{Colors.RESET}")
    elif ">>> OPENHVAC NETWORK LINK" in line or ">>> OPENHVAC HVAC BUS LINK" in line:
        line = f"{Colors.GREEN}{Colors.BOLD}{line}{Colors.RESET}"
    
    return line


def run_bus_sniffer(target: Optional[str] = None, keep_alive: bool = True) -> int:
    """Connects to OpenHVAC device on port 8888 and streams live diagnostics and UART frames.
    
    Args:
        target: Target IP address or IP:PORT (defaults to interactive prompt if omitted)
        keep_alive: Whether to periodically send background heartbeats to prevent 10s watchdog timeout (default: True)
    """
    if not target or target == "auto":
        try:
            target = input(f"{Colors.CYAN}Enter OpenHVAC device IP address: {Colors.RESET}").strip()
        except (KeyboardInterrupt, EOFError):
            print()
            return 0

    if not target:
        log_error("Device IP address is required (e.g. 'python build.py --sniff 192.168.3.214')")
        return 1

    host = target
    port = 8888
    if ":" in target:
        parts = target.split(":", 1)
        host = parts[0]
        try:
            port = int(parts[1])
        except ValueError:
            log_error(f"Invalid port in '{target}'")
            return 1

    log_info(f"Connecting to OpenHVAC Diagnostic Link at {Colors.BOLD}{host}:{port}{Colors.RESET}...")

    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    s.settimeout(5.0)

    try:
        s.connect((host, port))
    except (socket.timeout, TimeoutError):
        log_error(f"Connection timed out reaching {host}:{port}. Verify the board is powered and on the network.")
        return 1
    except ConnectionRefusedError:
        log_error(f"Connection refused by {host}:{port}. Ensure diagnostic link is active on port {port}.")
        return 1
    except Exception as e:
        log_error(f"Failed to connect to {host}:{port}: {e}")
        return 1

    mode_info = f"Keep-Alive: {Colors.GREEN}Active{Colors.RESET}" if keep_alive else f"Watchdog: {Colors.YELLOW}10s Inactivity Auto-Close{Colors.RESET}"
    log_info(f"Connected! Live telemetry stream [{mode_info}] (Press {Colors.BOLD}Ctrl+C{Colors.RESET} or {Colors.BOLD}q{Colors.RESET} to exit)...")
    print()

    # Short read timeout to keep loop responsive for keep-alives and Ctrl+C
    s.settimeout(0.2)

    buffer = ""
    last_keepalive = time.time()

    try:
        while True:
            # Check for incoming terminal keystrokes (if stdin is interactive)
            if sys.stdin.isatty():
                if sys.platform != "win32":
                    r, _, _ = select.select([sys.stdin], [], [], 0)
                    if r:
                        ch = sys.stdin.read(1)
                        if ch in ('q', 'Q', '\x03', '\x04'):
                            break
                        s.sendall(ch.encode("latin1"))

            # Send periodic background keep-alive to refresh ESP32 10s watchdog
            now = time.time()
            if keep_alive and (now - last_keepalive >= 4.0):
                try:
                    s.sendall(b"\n")
                    last_keepalive = now
                except Exception:
                    break

            try:
                chunk = s.recv(4096)
                if not chunk:
                    log_warn("Device closed diagnostic connection.")
                    break

                text = chunk.decode("latin1", errors="replace")
                buffer += text

                while "\n" in buffer:
                    line, buffer = buffer.split("\n", 1)
                    line = line.rstrip("\r")
                    colored_line = colorize_frame_line(line)
                    sys.stdout.write(colored_line + "\n")
                    sys.stdout.flush()

            except (socket.timeout, TimeoutError):
                continue

    except KeyboardInterrupt:
        # Graceful exit on Ctrl+C
        pass
    finally:
        # Flush any remaining buffer text
        if buffer:
            sys.stdout.write(colorize_frame_line(buffer.rstrip("\r")) + "\n")
            sys.stdout.flush()

        # Send graceful quit signal to device and shutdown socket
        try:
            s.sendall(b"q")
            s.shutdown(socket.SHUT_RDWR)
        except Exception:
            pass
        s.close()
        print()
        log_info("Diagnostic session cleanly disconnected.")

    return 0
