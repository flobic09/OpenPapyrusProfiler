# Open Papyrus Profiler

A profiler for **Open Papyrus**, the Skyrim script engine replacement. It shows which scripts and functions use the most script
time, and how often each function is called and by whom, live in the game and as CSV reports.

The older SKSE profiler mods stop working under Open Papyrus, because they hook a place in the vanilla engine that Open Papyrus
no longer uses (Open Papyrus's own page lists them as incompatible). This tool measures Open Papyrus directly.

## What it does

* **Live page** in the SKSE Menu Framework: a graph of script time per second for the last three minutes, plus ranked tables of the
  heaviest scripts and functions, each with time, share of one core, slices per second and calls per second. Click a script to list its
  functions. Rank by script time or by number of calls.
* **Capture page**: start a timed capture (or stop it early). It writes three CSV files to the SKSE log folder, with a checkpoint every
  15 seconds so closing the game early still leaves the numbers.
* **On-screen overlay**: a small optional box in a corner of the screen that lists the heaviest scripts right now while you play.
  Off by default; choose the corner, size and opacity on the Settings page.
* **Settings page**: sizes of the graph and tables, and the overlay options. They are saved in `Data/SKSE/Plugins/OpenPapyrusProfiler.ui.json`.

The profiler only measures while a capture runs, the Live page is open or the overlay is shown. Otherwise the hook passes everything
straight through.

## Requirements

Checked against Open Papyrus 1.0.3 (full captures) and 1.1.0 (the profiler finds the engine functions in the new build; a full capture on 1.1.0 was not run before release).

* Open Papyrus, **with `OpenPapyrus.pdb` next to `OpenPapyrus.dll`** (the profiler finds the engine's functions through it; if the PDB
  is missing or from a different build, the profiler says so in its log and stays off).
* SKSE and the Address Library for your game version.
* The SKSE Menu Framework, for the pages and the overlay. Without it the profiler still works and writes CSV reports.

## Install

Install the zip with your mod manager (it is a FOMOD) and pick the build for your game:

| Build | For |
|---|---|
| New | Skyrim SE/AE 1.6.1170 and newer, including 1.7.x |
| Older | Skyrim VR, and SE/AE 1.6.1130 and older (including 1.5.97) |

Start the game, open the SKSE Menu Framework menu and find *Open Papyrus Profiler*. To switch the profiler off completely (nothing
hooked), set `"enabled": false` in `Data/SKSE/Plugins/OpenPapyrusProfiler.json` and restart the game.

## Settings file

`Data/SKSE/Plugins/OpenPapyrusProfiler.json`

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `true` | Nothing is hooked when this is false. |
| `countCalls` | `true` | Also count function calls and callers. |
| `autoCapture` | `false` | Start one capture by itself after the first save has loaded. |
| `skipSeconds` | `30` | Seconds after the load before that capture starts. |
| `captureSeconds` | `300` | Length of that capture. |
| `topN` | `60` | Rows written to the log (the CSV files have every row). |

## The reports

Files go to the SKSE log folder (`Documents/My Games/Skyrim Special Edition/SKSE`), named `OpenPapyrusProfiler_<date>_<time>_*.csv`:

* `_functions.csv`: per function: slices, total ms, percent of one core, average and maximum microseconds per slice, calls, calls per second.
* `_scripts.csv`: the same per script.
* `_callers.csv`: one row per caller and callee pair, with the number of calls. A caller of `(event)` means the engine or an event started
  the call. Good input for a flame graph or a call tree.

`OpenPapyrusProfiler.log` in the same folder has a summary and the top lists of each capture.

## How to read the numbers

* Open Papyrus runs scripts in slices of up to 100 instructions on its own worker threads. The profiler times each slice and charges it
  to the function that was running when the slice started.
* The time is wall-clock time per slice. It includes moments when a worker was paused by other game threads, so use it to **rank**
  what is heavy, not as an exact CPU cost.
* Calls are counted when the engine starts or finishes the call. A call that has to wait (the object is busy) is counted once, when it
  finally runs. A call is named after the type it was made on, so a function inherited from a parent script can show under the child.
* Time spent inside a native function that a script calls is charged to the script function that called it.

## Cost

While it measures, each slice costs two clock reads and a short lock, and each function call is looked up and counted. When it is not
measuring, the cost is one flag check per slice and per call.

## Build

SE/AE: CommonLibSSE-NG with MinHook and nlohmann-json (`ng.cmake`). VR and older: `plugin/` (CharmedBaryon's CommonLibSSE-NG through vcpkg,
`plugin/build.cmd`).

## License

Apache License 2.0, see `LICENSE`. Third-party notices are in `third-party/` and `package/OpenPapyrusProfiler-THIRD-PARTY.txt`. This tool does not
contain or modify any Open Papyrus code; it reads the engine's function addresses from the PDB at run time.
