"""Run the XZ Mods live stems server from the source tree, without the app window: for bench trials.

    python tools/live_stems_run.py --unit 192.168.12.147 --resources <resources folder> --data <data folder>

--resources  a folder with uv, xz-audio-helper and inference/ (the app's resources folder, or one prepared by
             tools/prepare_resources.py). inference/live_stems_worker.py is copied into it from this tree when it
             is missing or older.
--data       the app's data folder: where the separation engine is installed (engine-python, models,
             setup-<preset>.json) and where the live stems cache goes. Default: the installed app's.

It prints one line whenever something changes and stops on Ctrl+C. It sends packets only to the units named
(and, with --search, to XDJ-XZ units it hears on the Link). Nothing is broadcast.
"""
import argparse
import os
import shutil
import sys
import tempfile
from pathlib import Path

APP = Path(__file__).resolve().parents[1]
TOOLKIT = APP / "source" / "xdj-xz-toolkit"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--unit", action="append", default=[], help="a unit's IPv4 address; may be given more than once")
    parser.add_argument("--search", action="store_true", help="also listen for XDJ-XZ units on the Link's port 50000")
    parser.add_argument("--preset", default="fast")
    parser.add_argument("--resources", type=Path, required=True)
    parser.add_argument("--data", type=Path, default=Path(os.environ.get("LOCALAPPDATA", "")) / "com.opticmystic.xzmods")
    parser.add_argument("--cache-gb", type=float, default=5.0)
    parser.add_argument("--pace-mb", type=float, default=4.0, help="megabytes a second read from the unit's stick")
    parser.add_argument("--bind", help="this computer's address to serve from (default: the one that routes to the unit)")
    args = parser.parse_args()
    if not args.unit and not args.search:
        parser.error("give --unit ADDRESS or --search")
    resources = args.resources.resolve()
    worker, packaged = TOOLKIT / "builder" / "live_stems_worker.py", resources / "inference" / "live_stems_worker.py"
    if not packaged.is_file() or packaged.read_bytes() != worker.read_bytes():
        packaged.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(worker, packaged)
    cancel = Path(tempfile.gettempdir()) / f"xz-live-stems-{os.getpid()}.cancel"
    os.environ.update({"XZ_BUILDER_RESOURCES": str(resources), "XZ_BUILDER_DATA": str(args.data.resolve()),
                       "XZ_AUDIO_HELPER": str(resources / ("xz-audio-helper.exe" if os.name == "nt" else "xz-audio-helper")),
                       "XZ_BUILDER_CANCEL_FILE": str(cancel)})
    sys.path.insert(0, str(TOOLKIT))
    from builder import live_stems_service
    from builder.jobs import Cancelled, Job

    class Console(Job):
        last = None

        def progress(self, stage, message, **details):
            self.check()
            if stage != "live":
                print(f"  {stage}: {message}", flush=True)
                return
            status = details["status"]
            lines = [f"serving as {status['name']} (Link device {status['device']}) from {status['address']}:{status['control_port']}"
                     f"; engine {status['engine']['preset']} {'on ' + status['engine']['device'] if status['engine']['running'] else 'idle'}"
                     f"; cache {status['cache']['tracks']} tracks, {status['cache']['bytes'] / 1e6:.0f} MB; search {status['search']}"]
            for unit in status["units"]:
                for deck in unit["decks"]:
                    track = deck["track"]
                    text = f"  {unit['address']} deck {deck['deck']}: " + ("answers" if deck["answering"] else "no answer")
                    if deck["loaded"]:
                        text += f", track {deck['key']} loaded"
                    if deck["bound"]:
                        text += f", stems on the deck: {deck['in_ram']} of {deck['needed']} pages in RAM"
                    if track:
                        text += f" | {track['state']}"
                        if track["state"] == "fetching" and track["size"]:
                            text += f" {100 * track['fetched'] // track['size']}%"
                        if track["pages"]:
                            text += f" {track['built']}/{track['pages']} pages"
                        if track["speed"]:
                            text += f", {track['speed']:.1f} x playing speed"
                        if track["first_stems_s"] is not None:
                            text += f", first stems after {track['first_stems_s']} s"
                        if track["cached"]:
                            text += ", from the cache"
                        if track.get("recoveries"):
                            text += f", {track['recoveries']} file service refusals got over"
                        if track["error"]:
                            text += f": {track['error']}"
                    lines.append(text)
            if lines != self.last:
                self.last = lines
                print("\n".join(lines), flush=True)

    request = {"method": "live_stems_serve", "units": args.unit, "search": args.search, "preset": args.preset,
               "cache_bytes": int(args.cache_gb * (1 << 30)), "pace_bytes_per_s": args.pace_mb * (1 << 20)}
    server = live_stems_service.Server(request, Console(str(cancel)), resources, bind=args.bind)
    try:
        server.run()
    except (Cancelled, KeyboardInterrupt):
        print("stopped")
    finally:
        try:
            cancel.unlink()
        except OSError:
            pass


if __name__ == "__main__":
    main()
