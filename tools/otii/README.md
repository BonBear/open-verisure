# Otii Arc power from a script

`otii_power.py` switches the Otii Arc main output on and off from the command line, so an agent or
a script can power a board on the bench without the Otii 3 GUI and without an Otii licence.

It starts its own `otii_core.exe` from the installed Otii 3 app, connects to it on the named pipe
`\\.\pipe\com.qoitech.otii3`, and sends `set_float mainvolt`, `set_float maxcur` and
`set_bool main on/off`. The protocol is described in the OpenOtii repository
(`docs/protocol.md`). Windows only; no Python packages beyond the standard library.

## Usage

```powershell
# 3.3 V, 500 mA limit, hold for 15 minutes (default 900 s), then switch off
py -3.12 tools/otii/otii_power.py on 3.3 0.5 --seconds 900

# Switch the output off now
py -3.12 tools/otii/otii_power.py off
```

- `on VOLTS AMPS [--seconds N]`: sets the voltage (0.5–5.0 V) and the current limit (up to 5 A),
  turns the output on, and holds it until the time runs out or Ctrl+C. It then turns the output off
  and stops the core. It prints `ON: …` when the output is on and `OFF` when it is off again.
- `off`: turns the output off and stops the core. Use it whenever you are not sure the output is off.
- If the Arc cuts the output on over-current, `on` prints `ALERT: … main-overcurr` and stops.

## Running it from an agent

Run `on` as a **background** command so the agent can keep working while the board is powered:

```bash
py -3.12 tools/otii/otii_power.py on 3.3 0.5 --seconds 900 > scratch/otii_power.log 2>&1
```

Wait for the `ON:` line in the log before measuring. When the work is done, **always** run
`py -3.12 tools/otii/otii_power.py off` as well. Stopping a background task usually kills the
process hard. A hard kill skips the clean switch-off, and the Arc output then **stays on**.

## Things to know

- **Only one program can own the Arc.** The tool refuses to start while the Otii 3 app or another
  `otii_core.exe` is running. Close the GUI first. Do not share a session with the GUI.
- **Inrush current:** boards with a large reservoir capacitor can trip a low current limit at
  switch-on. The GW-AUD-VB voicebox (330 µF) trips at 200 mA and runs at 500 mA. Raise the limit
  only as far as the board needs, and check the board's ratings before you choose a voltage.
- **Core location:** the tool uses the newest `%LOCALAPPDATA%\otii3\app-*\resources\otii_core.exe`
  automatically, so Otii updates do not break it. Set `OTII_CORE` to use another core.
- **Project data:** each run uses a throw-away project in the temp folder and deletes it afterwards.
  The tool never opens a user's Otii project.
- **Device ids change per run:** the core gives the Arc a new session id each start, so do not
  hard-code it.
- **Not a recorder:** this tool only switches power. For current recordings, see the
  `TOOLS/OTII*` entries in `.agents/memory/bench_tools.md`.
