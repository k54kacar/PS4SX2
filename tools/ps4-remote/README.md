# Remote test link

(AI-assisted) Lets a PC on the same network test PS4SX2: press buttons, start a game, load a save state, go back to the
main menu and take screenshots. It only works inside PS4SX2, not on the PS4 home screen, and it cannot install or start
the app.

**It is off by default.** Without `/data/PS4SX2/remote.conf` the console starts no thread and makes no connection.

## Set up

1. Make up a key of at least 16 characters, for example with `python -c "import secrets; print(secrets.token_hex(16))"`.
2. On the PS4, `/data/PS4SX2/remote.conf`:
   ```
   host=<IP of the PC>
   port=19423
   key=<the key>
   ```
3. On the PC, `tools/ps4-remote/remote.conf` (ignored by git): the same three lines and `console=<IP of the PS4>`.
4. Allow TCP port 19423 from the PS4 in the firewall of the PC.
5. `python ps4remote.py serve`, then start PS4SX2.

The server also receives the live log (`telemetry.conf`, same port), so do not run `ps4-live-monitor` at the same time.

## Use

```
python ps4remote.py status
python ps4remote.py launch "/data/PS4SX2/games/Game.iso"
python ps4remote.py load 3
python ps4remote.py press down down cross
python ps4remote.py shot screen.png
python ps4remote.py menu
```

Scripts can import `Console`. `Console.play` takes a route; lengths in PS2 frames (`"50f"`) follow the emulated PS2, so a
route covers the same part of the game at 60% speed as at 100%.

## Safety

- The console connects to the PC; nothing listens on the PS4.
- The PC proves that it knows the key with an MD5 of the key and a value that changes for every connection. The key is
  not sent, but the commands are not encrypted: use it on your own network only, and remove `remote.conf` afterwards.
- When the connection drops or the PC is silent for 20 seconds, all buttons are released.
- Screenshots wait for the GPU and stop the picture for a moment: do not take them during a speed test.
