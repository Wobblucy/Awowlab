#!/usr/bin/env python3
"""
Stage the files for an AwowLab release, reusing archives that have not changed.

This script:
1. Empties the release folder
2. Copies AwowLab.exe, AwowLabOverlay.exe, the updater (twice, see DIRECT_FILES) and awowlab.ico
3. Builds shaders.zip and data.zip, reusing the copy in release-cache/ when
   the source folder has not changed, and checks each holds its required files

It stops there. The manifest, version.json, signature and checksums come from
generate-manifest.py, and tools/release/release.py runs both in order, so
normally you run that instead.

Static assets (maps, spell icons, and the big files of AwowLab/data, GAME_DATA
below) are not staged here. They live on a separate assets release; see
docs/UPDATE-FLOW.md, Step 8. --game-data writes the GameData archives for it.

Usage:
    python tools/release/package-release.py <version> [--build-dir DIR] [--out DIR]

Example:
    python tools/release/package-release.py 1.1.2
"""

import argparse
import hashlib
import importlib.util
import json
import re
import shutil
import sys
import zipfile
from pathlib import Path

import awowlab_config

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import db2_layouts  # noqa: E402

spec = importlib.util.spec_from_file_location('generate_assets_hashes',
                                              Path(__file__).with_name('generate-assets-hashes.py'))
assets_tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(assets_tool)


REPO_ROOT = Path(awowlab_config.REPO_ROOT)

# Defaults, all relative to the repository root
DEFAULT_BUILD_DIR = REPO_ROOT / 'out' / 'build' / 'x64-release'
DEFAULT_RELEASE_DIR = REPO_ROOT / 'release'
DEFAULT_CACHE_DIR = REPO_ROOT / 'release-cache'


def app_dir(build_dir: Path) -> Path:
    """Folder the x64-release build writes AwowLab.exe into."""
    return Path(build_dir) / 'AwowLab' / 'Release'


# Archives that ship with every versioned release.
#
# 'source' is relative to the build output folder when 'from_build' is set,
# otherwise to the repository root. 'required_files' are paths inside the
# archive that MUST be present; packaging stops if any are missing, which
# catches both an incomplete source folder and a stale cached ZIP.
ARCHIVE_SOURCES = {
    'shaders.zip': {
        'source': 'shaders',
        'from_build': True,
        'extract_to': 'shaders',
        'required_files': ['floor_vert.spv', 'floor_frag.spv',
                           'sphere_vert.spv', 'sphere_frag.spv'],
    },
    'data.zip': {
        'source': 'AwowLab/data',
        'from_build': False,
        'extract_to': 'data',
        'required_files': ['lang/en_US.csv', 'fonts/NotoSans-Regular.ttf', 'example_plans/xalatath-mythic.awplan'],
        'leave_out': 'GAME_DATA',
    },
}

# The big files of AwowLab/data, which change once a patch at most. data.zip is
# downloaded whole whenever anything in it changes, so these are left out of it
# and ship on the assets release as the parts of one chunked archive: an update
# fetches only the parts that changed. The updater empties data/ before it
# unpacks data.zip, so they get a folder of their own (awow::shippedDataFile
# looks there first).
#
# Never renumber a part: an install remembers what it has by number. A part can
# add and replace files but not delete them.
GAME_DATA_GROUP = 'GameData'
GAME_DATA_FOLDER = 'gamedata'
GAME_DATA = [
    # part, archive, files relative to AwowLab/data
    (1, 'GameData-Models-12.1.zip', ['season_models_12.1.awmp']),
    (2, 'GameData-Models-12.2.zip', ['season_models_12.2.awmp']),
    (3, 'GameData-Spells.zip', ['spellnames/spell_names.csv.gz', 'spell_icon_table.bin']),
]


def game_data_files() -> list:
    return [name for _, _, files in GAME_DATA for name in files]

# Files copied as they are: (source, path in the release folder).
# The updater goes in twice. The copy at the root is what a new user downloads
# to install; updater/AwowLabUpdater.exe is the one an installed app keeps up
# to date through the manifest. Both upload as AwowLabUpdater.exe, so they
# have to be the same file.
DIRECT_FILES = [
    ('build', 'AwowLab.exe', 'AwowLab.exe'),
    ('build', 'AwowLabOverlay.exe', 'AwowLabOverlay.exe'),
    ('build', 'updater/AwowLabUpdater.exe', 'AwowLabUpdater.exe'),
    ('build', 'updater/AwowLabUpdater.exe', 'updater/AwowLabUpdater.exe'),
    ('repo', 'AwowLab/awowlab.ico', 'awowlab.ico'),
]


def sha256_file(filepath: Path) -> str:
    """Calculate SHA256 hash of a file."""
    sha256 = hashlib.sha256()
    with open(filepath, 'rb') as f:
        for chunk in iter(lambda: f.read(65536), b''):
            sha256.update(chunk)
    return sha256.hexdigest()


def hash_directory(directory: Path, leave_out: list = ()) -> str:
    """Hash the names, sizes and modification times of every file in a folder.

    Cheap change detection for the archive cache: it changes when a file is
    added, removed or touched, without reading any contents.
    """
    if not directory.exists():
        return ""

    sha256 = hashlib.sha256()
    for filepath in sorted(directory.rglob('*')):
        if filepath.is_file() and filepath.relative_to(directory).as_posix() not in leave_out:
            stat = filepath.stat()
            sha256.update(str(filepath.relative_to(directory)).encode('utf-8'))
            sha256.update(str(stat.st_size).encode('utf-8'))
            sha256.update(str(int(stat.st_mtime)).encode('utf-8'))
    return sha256.hexdigest()


def create_zip(source_dir: Path, zip_path: Path, leave_out: list = ()) -> None:
    """Create a ZIP archive from a directory, skipping dot files and leave_out."""
    print(f"  Creating {zip_path.name} from {source_dir}...")

    with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED) as zf:
        file_count = 0
        for filepath in source_dir.rglob('*'):
            if (filepath.is_file() and not filepath.name.startswith('.')
                    and filepath.relative_to(source_dir).as_posix() not in leave_out):
                zf.write(filepath, filepath.relative_to(source_dir))
                file_count += 1
                if file_count % 1000 == 0:
                    print(f"    {file_count} files...")
        print(f"    Done: {file_count} files")


def missing_archive_entries(zip_path: Path, required_files: list) -> list:
    """Return the required paths that are not inside the archive."""
    if not required_files:
        return []
    with zipfile.ZipFile(zip_path, 'r') as zf:
        present = {name.replace('\\', '/') for name in zf.namelist()}
    return [f for f in required_files if f not in present]


def verify_archive_contents(zip_path: Path, required_files: list) -> None:
    """Stop if the archive is missing any required entries.

    Catches the case where a cached ZIP predates a file being added to the
    source folder, so a critical file silently goes missing.
    """
    missing = missing_archive_entries(zip_path, required_files)
    if missing:
        print(f"\nERROR: {zip_path.name} is missing required file(s): {', '.join(missing)}")
        print("  Delete the cached ZIP in release-cache/ and re-run to rebuild it,")
        print("  or confirm the file exists in the source directory.")
        sys.exit(1)


def cached_zip_state(zip_name: str, source_dir: Path, cache_dir: Path, leave_out: list = ()) -> str:
    """'missing', 'cached' or 'rebuild' for an archive, without touching anything."""
    current_hash = hash_directory(source_dir, leave_out)
    if not current_hash:
        return 'missing'
    cached_zip = cache_dir / zip_name
    hash_file = cache_dir / f"{zip_name}.hash"
    if cached_zip.exists() and hash_file.exists() and hash_file.read_text().strip() == current_hash:
        return 'cached'
    return 'rebuild'


def get_or_create_cached_zip(zip_name: str, source_dir: Path, cache_dir: Path,
                             leave_out: list = ()) -> Path | None:
    """Return the cached ZIP, building it first if the source changed."""
    state = cached_zip_state(zip_name, source_dir, cache_dir, leave_out)
    if state == 'missing':
        print(f"  Warning: Source directory not found: {source_dir}")
        return None

    cached_zip = cache_dir / zip_name
    if state == 'cached':
        print(f"  Using cached {zip_name} (source unchanged)")
        return cached_zip

    print(f"  Building {zip_name} (no cache, or source changed)")
    cache_dir.mkdir(parents=True, exist_ok=True)
    create_zip(source_dir, cached_zip, leave_out)
    (cache_dir / f"{zip_name}.hash").write_text(hash_directory(source_dir, leave_out))
    return cached_zip


def archive_source(config: dict, build_dir: Path) -> Path:
    base = app_dir(build_dir) if config['from_build'] else REPO_ROOT
    return base / config['source']


def left_out(config: dict) -> list:
    return game_data_files() if config.get('leave_out') == 'GAME_DATA' else []


def build_game_data(assets_dir: Path) -> None:
    """Write the GAME_DATA archives into an assets folder.

    The same contents always make the same bytes (no times, fixed order), so a
    part nobody changed keeps its hash and is not downloaded again.
    """
    data = REPO_ROOT / 'AwowLab' / 'data'
    for _, zip_name, files in GAME_DATA:
        path = Path(assets_dir) / zip_name
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            for name in sorted(files):
                info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.create_system = 0
                zf.writestr(info, (data / name).read_bytes(), compresslevel=9)
        print(f"  {zip_name}: {path.stat().st_size / (1024 * 1024):.1f} MB")


def game_data_problems(assets_data: dict) -> list:
    """Files of AwowLab/data that the recorded assets release doesn't hold as they are now."""
    group = assets_data.get('chunked_archives', {}).get(GAME_DATA_GROUP)
    if not group:
        return [f"assets-hashes.json has no {GAME_DATA_GROUP}; its files would reach nobody"]
    recorded = {n: h for c in group.get('chunks', []) for n, h in c.get('files', {}).items()}
    problems = []
    for name in game_data_files():
        path = REPO_ROOT / 'AwowLab' / 'data' / name
        if not path.is_file():
            problems.append(f"AwowLab/data/{name} is missing")
        elif recorded.get(name) != sha256_file(path):
            problems.append(f"AwowLab/data/{name} is not the one on {assets_data.get('assets_tag')}; "
                            "cut a new assets release (--game-data, then --assets-tag/--assets-dir)")
    return problems


def map_problems(assets_data: dict) -> list:
    """World maps and their bounds that the recorded assets release doesn't hold as they are now."""
    recorded = assets_data.get('archives', {}).get('Worldmaps.zip', {}).get('files', {})
    folder = REPO_ROOT / 'AwowLab' / 'PNG' / 'Worldmaps'
    # A changed file, a new one, and one that went
    here = {p.name for p in folder.iterdir() if p.suffix in ('.png', '.csv')}
    changed = [name for name in sorted(here | {n for n in recorded if n.endswith(('.png', '.csv'))})
               if name not in here or recorded.get(name) != assets_tool.content_hash(name, (folder / name).read_bytes())]
    return [f"AwowLab/PNG/Worldmaps/{name} is not the one on {assets_data.get('assets_tag')}; cut a new assets release"
            for name in changed]


def data_version() -> str:
    """The game version the app loads its data for."""
    header = (REPO_ROOT / 'AwowLab' / 'Core' / 'UnifiedSettings.h').read_text(encoding='utf-8')
    return re.search(r'spellDataVersion = "([^"]+)"', header).group(1)


# What the app shows nothing without, and says nothing about
VERSIONED_DATA = ['spell_data_{}.bin', 'class_spells_{}.bin', 'cooldown_modifiers_{}.json', 'haste_buffs_{}.json',
                  'hero_talents_{}.json', 'boss_spell_hints_{}.json']
OTHER_DATA = ['enemy_spell_facts.json', 'creature_sizes.csv', 'charge_spells.json', 'encounter_norms.json',
              'season_encounters.json', 'season_zones.json', 'plan_page.html', 'spell_icon_table.bin',
              'spellnames/spell_names.csv.gz']
DATA_FOLDERS = {'triggers': '*.json', 'boss_timelines': '*.awplan', 'encounter_previews': '*.awrc'}


def recorded_data() -> dict:
    """What the data tools noted about the files they made: game build and hash."""
    with open(db2_layouts.BUILDS_PATH, encoding='utf-8') as f:
        return json.load(f)


def data_builds() -> dict:
    """The full game build each data file was made from, by its name without the version."""
    version = data_version()
    recorded = recorded_data()
    names = [n.format(version) for n in VERSIONED_DATA] + ['spell_names.csv.gz', 'spell_icon_table.bin']
    builds = {n.split('.')[0].removesuffix('_' + version.split('.')[0]): recorded.get(n, {}).get('build', 'unknown') for n in names}
    data = REPO_ROOT / 'AwowLab' / 'data'
    builds['enemy_spell_facts'] = json.loads((data / 'enemy_spell_facts.json').read_text(encoding='utf-8')).get('build', 'unknown')
    for recipe in sorted((data / 'encounter_previews').glob('*.awrc')):
        found = re.search(rb'\d+\.\d+\.\d+\.\d{5,}', recipe.read_bytes()[:400])
        builds[f"encounter_previews/{recipe.name}"] = found.group(0).decode() if found else 'unknown'
    return builds


def data_problems() -> list:
    """What is missing from AwowLab/data, or was made from another build than the rest."""
    version, data = data_version(), REPO_ROOT / 'AwowLab' / 'data'
    problems = []
    if version != db2_layouts.DEFAULT_VERSION:
        problems.append(f"the app loads {version} data, but the tools make {db2_layouts.DEFAULT_VERSION} "
                        "(UnifiedSettings.h and tools/db2_layouts.py)")
    problems += [f"{name} is missing" for name in [n.format(version) for n in VERSIONED_DATA] + OTHER_DATA
                 if not (data / name).is_file()]
    problems += [f"{folder}/ has no {pattern}" for folder, pattern in DATA_FOLDERS.items()
                 if not any((data / folder).glob(pattern))]
    if problems:
        return problems
    for name, made in recorded_data().items():
        path = data / ('spellnames/' + name if name == 'spell_names.csv.gz' else name)
        if 'sha256' in made and path.is_file() and made['sha256'] != db2_layouts.data_hash(path):
            problems.append(f"{name} is not the one its tool made last; copy that here or make it again")
    builds = data_builds()
    if len(set(builds.values())) > 1 or 'unknown' in builds.values():
        problems.append("the files are not all from one build of the game; make the older ones again:\n    "
                        + "\n    ".join(f"{build}  {name}" for name, build in sorted(builds.items())))
    return problems


def direct_file_source(origin: str, rel: str, build_dir: Path) -> Path:
    return (app_dir(build_dir) if origin == 'build' else REPO_ROOT) / rel


def stage_release(release_dir: Path, build_dir: Path, cache_dir: Path,
                  dry_run: bool = False) -> list:
    """Empty release_dir and fill it with the executables and archives.

    Returns the staged paths relative to release_dir. With dry_run, prints
    what would be written and changes nothing. Stops (sys.exit) when a source
    file is missing or an archive lacks a required file.
    """
    release_dir = Path(release_dir)
    staged = []
    missing = []

    for origin, rel, _ in DIRECT_FILES:
        src = direct_file_source(origin, rel, build_dir)
        if not src.exists() and str(src) not in missing:
            missing.append(str(src))
    for zip_name, config in ARCHIVE_SOURCES.items():
        src = archive_source(config, build_dir)
        if not src.is_dir():
            missing.append(f"{src} (for {zip_name})")
    if missing and dry_run:
        # A dry run before a build: the build step would create these
        print("  not built yet (a real run stops if the build does not produce them):")
        for m in missing:
            print(f"    {m}")
    elif missing:
        print("ERROR: the build is incomplete; these are missing:")
        for m in missing:
            print(f"  {m}")
        print("Build the x64-release preset first (or point --build-dir at one).")
        sys.exit(1)

    if dry_run:
        if release_dir.exists():
            print(f"  would empty {release_dir}")
        for origin, rel, dst in DIRECT_FILES:
            src = direct_file_source(origin, rel, build_dir)
            print(f"  would copy {src} -> {release_dir / dst}")
            staged.append(dst)
        for zip_name, config in ARCHIVE_SOURCES.items():
            src = archive_source(config, build_dir)
            state = cached_zip_state(zip_name, src, cache_dir, left_out(config))
            if state == 'missing':
                print(f"  would build {zip_name} from {src} once it exists, then copy to {release_dir / zip_name}")
            elif state == 'cached':
                print(f"  would copy cached {cache_dir / zip_name} -> {release_dir / zip_name}")
            else:
                print(f"  would build {cache_dir / zip_name} from {src}, then copy to {release_dir / zip_name}")
            staged.append(zip_name)
        return staged

    if release_dir.exists():
        shutil.rmtree(release_dir)
    release_dir.mkdir(parents=True)
    print(f"Emptied release directory: {release_dir}")

    print("\nCopying files...")
    for origin, rel, dst in DIRECT_FILES:
        src = direct_file_source(origin, rel, build_dir)
        dst_path = release_dir / dst
        dst_path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst_path)
        print(f"  {dst}: {src.stat().st_size / (1024 * 1024):.1f} MB")
        staged.append(dst)

    print("\nProcessing archives...")
    for zip_name, config in ARCHIVE_SOURCES.items():
        cached_zip = get_or_create_cached_zip(zip_name, archive_source(config, build_dir), cache_dir,
                                              left_out(config))
        verify_archive_contents(cached_zip, config.get('required_files', []))
        shutil.copy2(cached_zip, release_dir / zip_name)
        print(f"    Copied to release: {cached_zip.stat().st_size / (1024 * 1024):.1f} MB")
        staged.append(zip_name)

    return staged


def main():
    parser = argparse.ArgumentParser(description='Stage the files for an AwowLab release.')
    parser.add_argument('version', nargs='?', help='Version number (e.g. 1.1.2)')
    parser.add_argument('--game-data', type=Path, metavar='ASSETS_DIR',
                        help='Only write the GameData archives into this assets folder')
    parser.add_argument('--build-dir', type=Path, default=DEFAULT_BUILD_DIR,
                        help='x64-release build folder (default: out/build/x64-release)')
    parser.add_argument('--out', type=Path, default=DEFAULT_RELEASE_DIR,
                        help='Release folder to fill (default: release)')
    parser.add_argument('--cache-dir', type=Path, default=DEFAULT_CACHE_DIR,
                        help='Where built archives are kept between runs (default: release-cache)')
    args = parser.parse_args()

    if args.game_data:
        if not args.game_data.is_dir():
            parser.error(f"{args.game_data} is not a folder")
        build_game_data(args.game_data)
        return
    if not args.version:
        parser.error('a version is needed')

    print(f"Staging AwowLab v{args.version}")
    print("=" * 50)
    stage_release(args.out, args.build_dir, args.cache_dir)

    print(f"\nStaged in: {Path(args.out).absolute()}")
    print("Next: python tools/release/generate-manifest.py "
          f"{args.out} {args.version}   (or use tools/release/release.py for the whole run)")


if __name__ == '__main__':
    main()
