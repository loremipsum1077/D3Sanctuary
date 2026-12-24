"""The bridge as play_native.py starts it: it stops when its standard input ends.

    run_bridge.py TABLES RECORDING GAME_PORT SERVER_PORT LOGIN_PORT
"""
import _thread
import os
import sys
import threading
from pathlib import Path

sys.path.append(str(Path(__file__).resolve().parents[1] / "pc_v1"))
from native_bridge import NativeBridge  # noqa: E402


def stop_with_input():
    while os.read(0, 4096):
        pass
    _thread.interrupt_main()        # NativeBridge.run stops on it as on Ctrl+C


def main(tables, recording, *ports):
    with open(recording, "ab", buffering=0) as file:
        game_port, server_port, login_port = map(int, ports)
        try:
            bridge = NativeBridge(tables, file, game_port, server_port, login_port)
        except OSError as error:
            sys.exit(f"port {game_port} is not free: {error}")
        if not bridge.login:
            bridge.close()
            sys.exit(f"port {login_port}, for the login server, is not free")
        try:
            threading.Thread(target=stop_with_input, daemon=True).start()
            bridge.run()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main(*sys.argv[1:])
