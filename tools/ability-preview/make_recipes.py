#!/usr/bin/env python3
"""
Every shipped Encounter Preview recipe, and the addon's fight files, made from the installed game.

  python make_recipes.py WORK --build 12.2.0.71601                 all of them
  python make_recipes.py WORK --build 12.2.0.71601 --only 3540     one or more, by their encounter id in logs
  python make_recipes.py WORK --build 12.2.0.71601 --ship          and put them where the app and the addon have them

WORK takes the game's art, so keep it outside the repository. BOSSES below says what each was made with; what the
options mean is in docs/UPDATE-FLOW.md, step 6c-2. A new season's bosses go in there.
"""
import argparse
import json
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
DATA = REPO / "AwowLab" / "data"
OLD_HINTS = ["--hints", str(DATA / "boss_spell_hints_12.1.json")]

# By encounter id in logs: the journal's id, the boss's display, and what else build_preview.py is told
BOSSES = {
    3540: (2902, 144594, ["--hidden", "1311501:seen"]),
    3541: (2903, 147708, ["--hidden", "1308765"]),
    3542: (2904, 147749, []),
    3543: (2905, 145383, ["--hidden", "1327606"]),
    3544: (2906, 146703, ["--hidden", "1317638", "1324007"]),
    3545: (2907, 147714, ["--hidden", "1319756:seen"]),
    3546: (2908, 146141, ["--hidden", "1329815:seen", "1317336", "1318029", "1318380", "1318395", "1319406", "1321044",
                          "1321961", "1322026", "1323919", "1324565", "1326921", "1331538", "1335428", "1335429",
                          "1335431", "1335433", "1337100"]),
    3547: (2909, 147740, ["--phase-boss", "4:146537", "--drawn-as", "1315643=1315920=149564=5",
                          "--hidden", "1315523", "1329981", "1315634",
                          "--done-by", "1319686=Queen Ansurek=147741", "1322680=Chrome King Gallywix=148766",
                          "1319688=Nexus-King Salhadaar=147602", "1319689=Dimensius=147742",
                          "1319690=Alleria Windrunner=147743", "1319691=L'ura=147744"]),
    # Last season's two, made from this season's game files
    3492: (2895, 140369, ["--casts", "1292566", "1301512", "1313754", "--look", "Weakened Doomscale=145464",
                          "--hidden", "1295995:seen", "1313754:seen", "1300252", *OLD_HINTS]),
    3420: (2871, 142788, ["--casts", "1277002", "1277027", "1277101", "1277031", "1286033", "1287072", "1285425",
                          "1305959", "--hidden", "1293336", *OLD_HINTS]),
}


def make(encounter, work, game):
    """Everything for one boss. Returns what went wrong, or None."""
    journal, display, options = BOSSES[encounter]
    scene, rooms = work / str(journal), HERE / f"rooms_{encounter}.json"
    steps = [["build_preview.py", scene, *game, "--encounter", journal, "--boss", display, *options],
             ["pack_preview.py", scene, work / f"{encounter}.awap"]]
    if rooms.is_file():
        if json.loads(rooms.read_text(encoding="utf-8")).get("made"):
            steps.append(["extra_abilities.py", scene, rooms])
        steps.append(["write_addon_fight.py", scene, rooms, "--out", work / f"Fight{encounter}.lua"])
    steps.append(["write_recipe.py", scene, work / f"{encounter}.awrc", *game])
    with open(work / f"{encounter}.log", "w", encoding="utf-8") as log:
        for tool, *rest in steps:
            log.write(f"== {tool}\n")
            log.flush()
            done = subprocess.run([sys.executable, str(HERE / tool), *map(str, rest)], stdout=log, stderr=log)
            if done.returncode:
                return f"{tool} stopped; see {log.name}"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("work", type=Path)
    ap.add_argument("--build", required=True, help="full build, e.g. 12.2.0.71601; the install must match")
    ap.add_argument("--product", default="wowxptr", help="wow, wowt or wowxptr (default), see the install's .build.info")
    ap.add_argument("--only", type=int, nargs="*", choices=sorted(BOSSES), metavar="ENCOUNTER")
    ap.add_argument("--at-once", type=int, default=4, help="bosses made at the same time (default 4)")
    ap.add_argument("--ship", action="store_true", help="copy the results into AwowLab/data and the addon")
    args = ap.parse_args()
    work = args.work.resolve()
    if work == REPO or REPO in work.parents and "out" not in work.relative_to(REPO).parts[:1]:
        sys.exit("WORK would hold the game's art inside the repository; pick a folder outside it")
    work.mkdir(parents=True, exist_ok=True)

    failed = []

    def one(encounter):
        start = time.time()
        problem = make(encounter, work, ["--build", args.build, "--product", args.product])
        print(f"{encounter}: {problem or 'done'} ({time.time() - start:.0f} s)", flush=True)
        if problem:
            failed.append(encounter)

    wanted = args.only or list(BOSSES)
    with ThreadPoolExecutor(args.at_once) as pool:
        list(pool.map(one, wanted))
    if failed:
        sys.exit(f"{len(failed)} of {len(wanted)} failed; nothing was copied")
    if args.ship:
        for encounter in wanted:
            shutil.copy(work / f"{encounter}.awrc", DATA / "encounter_previews")
            if (work / f"Fight{encounter}.lua").is_file():
                shutil.copy(work / f"Fight{encounter}.lua", REPO / "addon" / "AwowLab")
        print("copied; raise the version of the art first if a released recipe changed (UPDATE-FLOW, step 6c-2)")


if __name__ == "__main__":
    main()
