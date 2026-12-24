#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0+
# (AI-assisted) PC side of the PS4SX2 remote test link. Standard library only. See README.md.
#
#   ps4remote.py serve                       wait for the console: live logs and remote control on one port
#   ps4remote.py status                      what is the console doing?
#   ps4remote.py press cross [down down ...] press buttons one after another
#   ps4remote.py launch <path>               start a game from the main menu
#   ps4remote.py load <slot>                 load a save state
#   ps4remote.py menu                        back to the main menu
#   ps4remote.py shot picture.jpg|png        the picture on the TV
#   ps4remote.py send "<command>"            any command line (RemoteProtocolPS4.h)
#
# Test scripts can use the Console class.
import argparse
import base64
import hashlib
import json
import pathlib
import queue
import socket
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
CONTROL_PORT = 19424  # this PC only


def read_config(path):
    config = {"port": "19423"}
    for line in pathlib.Path(path).read_text("utf-8").splitlines():
        name, separator, value = line.strip().partition("=")
        if separator and not name.startswith("#"):
            config[name.strip()] = value.strip()
    for name in ("host", "key", "console"):
        if not config.get(name):
            raise SystemExit(f"{path}: {name}= is missing")
    if len(config["key"]) < 16:
        raise SystemExit(f"{path}: the key needs at least 16 characters")
    return config


def auth_line(key, nonce):
    return "auth " + hashlib.md5(f"{key}:{nonce}".encode()).hexdigest()


# ---- Server: the console connects to it, commands arrive on a local port ----


class Server:
    def __init__(self, config, folder, control_port=CONTROL_PORT, quiet=False):
        self.config, self.folder, self.control_port, self.quiet = config, pathlib.Path(folder), control_port, quiet
        self.folder.mkdir(parents=True, exist_ok=True)
        self.link = None  # socket of the trusted remote session
        self.send_lock = threading.Lock()  # one writer at a time: commands and pings
        self.command_lock = threading.Lock()  # one command waits for its answer at a time
        self.answers = queue.Queue()
        self.errors = []  # "error pad ..." lines, which answer no waiting command

    def say(self, text):
        if not self.quiet:
            print(time.strftime("%H:%M:%S"), text, flush=True)

    def run(self):
        ready = threading.Event()
        threading.Thread(target=self.control, args=(ready,), daemon=True).start()
        if not ready.wait(5):
            raise SystemExit("the control port did not open")
        with socket.create_server((self.config["host"], int(self.config["port"]))) as server:
            self.say(f"waiting for {self.config['console']} on {self.config['host']}:{self.config['port']}")
            while True:
                client, address = server.accept()
                if address[0] != self.config["console"]:
                    client.close()
                    continue
                threading.Thread(target=self.console, args=(client,), daemon=True).start()

    def console(self, client):
        """The first line tells what connected: the live log (JSON) or the remote control."""
        with client:
            client.settimeout(60)
            stream = client.makefile("rb")
            try:
                first = stream.readline(4096)
                words = first.decode("utf-8", "replace").split()
                if words[:2] == ["hello", "PS4SX2-remote"] and len(words) == 4:
                    self.remote(client, stream, words[3])
                elif first.startswith(b"{"):
                    client.settimeout(None)
                    self.live_log(first, stream)
            except OSError as error:
                self.say(f"connection lost: {error}")

    def live_log(self, first, stream):
        path = self.folder / time.strftime("live_%Y-%m-%d_%H%M%S.log")
        self.say(f"live log: {path.name}")
        with open(path, "a", encoding="utf-8", newline="\n") as out:
            raw = first
            while raw:
                text = raw.decode("utf-8", "replace").rstrip()
                try:
                    item = json.loads(text)
                    kind = item.get("type", "log")
                    body = item.get("msg") if kind in ("log", "stage") else text
                    text = f"{item.get('boot_s', 0):9.2f} {kind:9} {str(body).rstrip()}"
                except (ValueError, AttributeError, TypeError):
                    pass
                out.write(text + "\n")
                out.flush()
                raw = stream.readline()
        self.say(f"live log ended: {path.name}")

    def remote(self, client, stream, nonce):
        client.sendall((auth_line(self.config["key"], nonce) + "\n").encode())
        if stream.readline(4096).strip() != b"ok auth":
            self.say("the console refused the key: is remote.conf the same on both sides?")
            return
        while not self.answers.empty():
            self.answers.get_nowait()
        client.settimeout(20)  # the console answers a ping every 5 s
        self.link = client
        self.say("remote control connected")
        closed = threading.Event()
        threading.Thread(target=self.keep_alive, args=(client, closed), daemon=True).start()
        try:
            while line := stream.readline(8192):
                text = line.decode("utf-8", "replace").strip()
                data = None
                if text.startswith("shot "):
                    data = stream.read(int(text.split()[4]))
                if text == "ok ping":
                    continue
                if text.startswith("error pad"):
                    self.errors.append(text)
                    self.say(text)
                else:
                    self.answers.put((text, data))
        finally:
            closed.set()
            if self.link is client:
                self.link = None
            self.answers.put(("error link: the console disconnected", None))
            self.say("remote control disconnected")

    def keep_alive(self, client, closed):
        while not closed.wait(5):
            try:
                with self.send_lock:
                    client.sendall(b"ping\n")
            except OSError:
                return

    def execute(self, line, timeout):
        """Sends one command; returns (answer, data). "pad" has no answer."""
        with self.command_lock:
            client = self.link
            if client is None:
                return "error link: the console is not connected", None
            while not self.answers.empty():
                self.answers.get_nowait()  # a late answer to something that timed out
            name = line.split(" ", 1)[0]
            try:
                with self.send_lock:
                    client.sendall((line + "\n").encode())
            except OSError as error:
                return f"error link: {error}", None
            if name in ("pad", "ping"):
                return "ok " + name, None
            end = time.monotonic() + timeout
            while (left := end - time.monotonic()) > 0:
                try:
                    text, data = self.answers.get(timeout=left)
                except queue.Empty:
                    break
                words = text.split()
                # An error without "<command>:" is about the line that was just sent.
                refused = words[0] == "error" and not words[1].endswith(":")
                if data is not None or refused or words[1].rstrip(":") in (name, "link"):
                    return text, data
            return f"error timeout: no answer to {name} in {timeout:g} s", None

    def control(self, ready):
        with socket.create_server(("127.0.0.1", self.control_port)) as server:
            ready.set()
            while True:
                client, _ = server.accept()
                threading.Thread(target=self.control_client, args=(client,), daemon=True).start()

    def control_client(self, client):
        with client, client.makefile("rwb") as stream:
            for raw in stream:
                try:
                    request = json.loads(raw)
                    # The local port asks for the key too: other programs on this PC should not press buttons.
                    if request.get("key") != self.config["key"]:
                        answer, data = "error key", None
                    elif "\n" in request["send"]:
                        answer, data = "error one line at a time", None
                    else:
                        answer, data = self.execute(request["send"], float(request.get("timeout", 10)))
                except (ValueError, KeyError, AttributeError) as error:
                    answer, data = f"error request: {error}", None
                reply = {"answer": answer, "data": base64.b64encode(data).decode() if data else None}
                stream.write(json.dumps(reply).encode() + b"\n")
                stream.flush()


# ---- Client: for scripts and the command line ----


class RemoteError(Exception):
    pass


class Console:
    def __init__(self, config, control_port=CONTROL_PORT):
        self.key = config["key"]
        self.socket = socket.create_connection(("127.0.0.1", control_port), timeout=5)
        self.socket.settimeout(None)
        self.stream = self.socket.makefile("rwb")

    def close(self):
        self.stream.close()
        self.socket.close()

    def send(self, line, timeout=10):
        self.stream.write(json.dumps({"key": self.key, "send": line, "timeout": timeout}).encode() + b"\n")
        self.stream.flush()
        reply = json.loads(self.stream.readline())
        if reply["answer"].startswith("error"):
            raise RemoteError(f"{line.split()[0]}: {reply['answer']}")
        return reply["answer"], base64.b64decode(reply["data"]) if reply["data"] else None

    def status(self):
        text = self.send("status")[0].removeprefix("ok status ")
        fields, _, game = text.partition(" game=")
        result = dict(part.split("=", 1) for part in fields.split())
        return {"state": result["state"], "started": result["started"] == "1", "frame": int(result["frame"]),
                "steps": int(result["steps"]), "game": game}

    def wait_for(self, test, timeout, what, poll=0.5):
        """Waits until test(status) is true; a console that is restarting its menu is not an error."""
        end = time.monotonic() + timeout
        last = "no status yet"
        while time.monotonic() < end:
            try:
                last = self.status()
                if test(last):
                    return last
            except RemoteError as error:
                last = str(error)
            time.sleep(poll)
        raise RemoteError(f"waited {timeout:g} s for {what}; last: {last}")

    def press(self, *buttons, hold="120ms", gap="180ms"):
        """Presses the buttons one after another, for menus. "l1+r1+l3+r3" presses together."""
        for button in buttons:
            self.send(f"pad {button} {hold}")
            self.send(f"pad none {gap}")

    def play(self, steps):
        """A route: (buttons, length) or (buttons, length, lx, ly[, rx, ry]); lengths such as "50f" (PS2 frames)."""
        for step in steps:
            self.send("pad " + " ".join(str(part) for part in step))

    def wait_played(self, timeout):
        return self.wait_for(lambda s: s["steps"] == 0, timeout, "the last button press")

    def launch(self, path, timeout=30, start_timeout=120):
        self.send(f"launch {path}", timeout)
        return self.wait_for(lambda s: s["state"] == "game" and s["started"], start_timeout, "the game to start")

    def load(self, slot, timeout=30):
        return self.send(f"load {slot}", timeout)[0]

    def menu(self, timeout=60):
        if self.status()["state"] != "menu":
            self.send("menu", timeout)
            time.sleep(2)  # the menu starts as a new process
        return self.wait_for(lambda s: s["state"] == "menu", timeout, "the main menu")

    def shot(self, path, timeout=20):
        path = pathlib.Path(path)
        data = self.send("shot " + ("png" if path.suffix.lower() == ".png" else "jpg"), timeout)[1]
        path.write_bytes(data)
        return path


def main():
    parser = argparse.ArgumentParser(description="PS4SX2 remote test link")
    parser.add_argument("--conf", default=str(HERE / "remote.conf"), help="host=, port=, key= and console= (IP of the PS4)")
    parser.add_argument("--folder", default=str(HERE / "captures"), help="serve: where the live logs go")
    parser.add_argument("command", choices=("serve", "status", "press", "launch", "load", "menu", "shot", "send"))
    parser.add_argument("arguments", nargs="*")
    options = parser.parse_args()
    config = read_config(options.conf)
    if options.command == "serve":
        Server(config, options.folder).run()
        return
    try:
        console = Console(config)
    except OSError:
        raise SystemExit('the server is not running: start "ps4remote.py serve" first')
    try:
        if options.command == "press":
            console.press(*options.arguments)
            print("pressed", *options.arguments)
        elif options.command == "send":
            print(console.send(" ".join(options.arguments))[0])
        else:
            print(getattr(console, options.command)(*options.arguments))
    except RemoteError as error:
        raise SystemExit(str(error))


if __name__ == "__main__":
    sys.exit(main())
