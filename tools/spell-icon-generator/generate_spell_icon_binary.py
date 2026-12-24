#!/usr/bin/env python3
"""
Generate spell_icon_table.bin from spell_icon_table.csv.

Binary format:
  [Header] (16 bytes)
    uint32_t magic = 0x49434F4E ("ICON")
    uint32_t version = 1
    uint32_t num_filenames (unique icon count)
    uint32_t num_mappings (spell count)

  [String Table] (variable size)
    For each filename:
      uint16_t length
      char[length] filename (no null terminator)

  [Mapping Table] (6 bytes per entry)
    For each mapping (sorted by spell_id):
      uint32_t spell_id
      uint16_t filename_index

Icons new in a patch can be missing from the manifestinterfacedata export the
CSV was built from; their rows say NOT_FOUND. With --listfile (the community
listfile, see docs/CASC-EXTRACTION.md) those icon ids are named from it instead,
and the names are written to output/icons_from_listfile.txt: those images are
likely missing from the icon pack too and need extracting.

Usage:
    python generate_spell_icon_binary.py [--listfile community-listfile.csv]
    python generate_spell_icon_binary.py input.csv output.bin [--listfile ...]
"""

import csv
import struct
import sys
from pathlib import Path


MAGIC = 0x49434F4E  # "ICON" in ASCII
VERSION = 1


def read_icon_names(listfile_path: Path, wanted: set) -> dict:
    """File data id -> icon file name, for the ids wanted, from a listfile of
    "id;path" lines"""
    names = {}
    with open(listfile_path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            file_id, _, path = line.strip().partition(';')
            if file_id in wanted and path.lower().startswith('interface/icons/'):
                names[file_id] = path.rsplit('/', 1)[-1]
    return names


def generate_binary(csv_path: Path, bin_path: Path, listfile_path: Path = None) -> None:
    """Convert spell_icon_table.csv to binary format."""

    with open(csv_path, 'r', encoding='utf-8') as f:
        rows = list(csv.DictReader(f))

    # Icons the manifest didn't name, named from the listfile
    from_listfile = {}
    if listfile_path:
        unnamed = {row['icon_manifest_id'] for row in rows
                   if row['icon_filename'] == 'NOT_FOUND' and row['icon_manifest_id'] not in ('', '0')}
        from_listfile = read_icon_names(listfile_path, unnamed)
        print(f"  {len(from_listfile)} of {len(unnamed)} unnamed icons named from {listfile_path.name}")
        if from_listfile:
            out = csv_path.parent / 'icons_from_listfile.txt'
            out.write_text('\n'.join(sorted(n.lower() for n in from_listfile.values())) + '\n', encoding='utf-8')
            print(f"  Their file names: {out} (check the icon pack has them)")

    # Collect mappings
    mappings = []  # List of (spell_id, filename)

    for row in rows:
        spell_id = int(row['spell_id'])
        filename = row['icon_filename']
        if filename == 'NOT_FOUND':
            filename = from_listfile.get(row['icon_manifest_id'], filename)

        # Skip invalid entries
        if not filename or filename == 'NOT_FOUND':
            continue

        # Convert .blp to .png and lowercase (matches runtime behavior)
        if filename.lower().endswith('.blp'):
            filename = filename[:-4] + '.png'
        filename = filename.lower()

        mappings.append((spell_id, filename))

    print(f"  Loaded {len(mappings)} mappings")

    # Build unique filename string table
    unique_filenames = sorted(set(fn for _, fn in mappings))
    filename_to_index = {fn: i for i, fn in enumerate(unique_filenames)}

    print(f"  {len(unique_filenames)} unique filenames")

    # Sort mappings by spell_id for binary search
    mappings.sort(key=lambda x: x[0])

    # Write binary file
    print(f"Writing {bin_path}...")
    with open(bin_path, 'wb') as f:
        # Header (16 bytes)
        f.write(struct.pack('<I', MAGIC))           # magic
        f.write(struct.pack('<I', VERSION))         # version
        f.write(struct.pack('<I', len(unique_filenames)))  # num_filenames
        f.write(struct.pack('<I', len(mappings)))   # num_mappings

        # String table
        for filename in unique_filenames:
            encoded = filename.encode('utf-8')
            f.write(struct.pack('<H', len(encoded)))  # length (2 bytes)
            f.write(encoded)                           # filename bytes

        # Mapping table (6 bytes per entry)
        for spell_id, filename in mappings:
            filename_index = filename_to_index[filename]
            f.write(struct.pack('<I', spell_id))      # spell_id (4 bytes)
            f.write(struct.pack('<H', filename_index)) # filename_index (2 bytes)

    # Report sizes
    csv_size = csv_path.stat().st_size
    bin_size = bin_path.stat().st_size
    reduction = (1 - bin_size / csv_size) * 100

    print(f"\nResults:")
    print(f"  CSV size:    {csv_size / 1024 / 1024:.2f} MB")
    print(f"  Binary size: {bin_size / 1024 / 1024:.2f} MB")
    print(f"  Reduction:   {reduction:.1f}%")
    print(f"\nOutput: {bin_path}")


def main():
    script_dir = Path(__file__).parent

    args = sys.argv[1:]
    listfile_path = None
    if '--listfile' in args:
        i = args.index('--listfile')
        listfile_path = Path(args[i + 1])
        del args[i:i + 2]

    if len(args) >= 2:
        csv_path = Path(args[0])
        bin_path = Path(args[1])
    else:
        # Default paths
        csv_path = script_dir / "output" / "spell_icon_table.csv"
        bin_path = script_dir.parent.parent / "AwowLab" / "data" / "spell_icon_table.bin"

    if not csv_path.exists():
        print(f"Error: CSV file not found: {csv_path}")
        sys.exit(1)

    # Ensure output directory exists
    bin_path.parent.mkdir(parents=True, exist_ok=True)

    generate_binary(csv_path, bin_path, listfile_path)


if __name__ == "__main__":
    main()
