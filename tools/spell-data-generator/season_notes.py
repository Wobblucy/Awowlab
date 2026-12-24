#!/usr/bin/env python3
"""
A new season's boss notes in one run: read the tables from the installed game,
check them, and build the notes from them alone.

    python tools/spell-data-generator/season_notes.py --version 12.2 --out <staging>
        [--product wow] [--exports <dir>] [--skip-export]

1. db2-export/export_db2.py copies the tables out of the install and stops on a
   layout it doesn't know (docs/UPDATE-FLOW.md, step 2).
2. The season's dungeons in icon-culler/config.py are checked against the
   game's own Mythic+ season; its raids are listed for a look.
3. build_boss_rules.py writes one file per boss, the hints and skipped.md.

Nothing is installed: read <staging>/skipped.md, then copy the files as step 6d
of docs/UPDATE-FLOW.md says.
"""

import argparse
import subprocess
import sys
from pathlib import Path

import build_boss_rules as rules

EXPORT = Path(__file__).resolve().parent.parent / "db2-export" / "export_db2.py"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--version", default=rules.DEFAULT_VERSION)
    parser.add_argument("--out", required=True, help="folder for the notes")
    parser.add_argument("--product", default="wow", help="wow, wowt or wowxptr, see the install's .build.info")
    parser.add_argument("--exports", help="folder for the tables (default: AWOWLAB_DB2_DIR, else rawdb2/<version>)")
    parser.add_argument("--skip-export", action="store_true", help="use the tables that are already there")
    parser.add_argument("--measured", help="passed on to build_boss_rules.py")
    args = parser.parse_args()

    if not args.skip_export:
        command = [sys.executable, str(EXPORT), "--product", args.product, "--version", args.version]
        if args.exports:
            command += ["--out", args.exports]
        if subprocess.run(command).returncode:
            return 1

    exports = rules.resolve_db2_dir(args.exports, args.version)
    wrong, raids = rules.check_season(exports, rules.season_instances())
    for line in raids:
        print(line)
    if wrong:
        print("\n".join(wrong))
        print("Update TARGET_INSTANCES in tools/icon-culler/config.py and run again with --skip-export.")
        return 1

    command = [sys.executable, str(Path(rules.__file__)), str(exports), "--version", args.version, "--out", args.out]
    if args.measured:
        command += ["--measured", args.measured]
    return subprocess.run(command).returncode


if __name__ == "__main__":
    sys.exit(main())
