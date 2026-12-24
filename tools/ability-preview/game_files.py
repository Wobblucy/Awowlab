#!/usr/bin/env python3
"""
Files and tables from the local WoW install, by fileDataID and table name.

The reading is done by wow.export's own code, through
tools/external/wow.export/scripts/headless-serve.js (needs node and a wow.export
checkout, see that folder's README). Tables come back with column names, so a
column moving in a patch cannot silently shift a value; a renamed one raises
KeyError. Everything read is kept in --cache, per build. It is game art and data:
do not commit it.
"""
import csv
import os
import subprocess
import threading
from pathlib import Path

csv.field_size_limit(2**31 - 1)
REPO_ROOT = Path(__file__).resolve().parents[2]
SERVER = REPO_ROOT / "tools/external/wow.export/scripts/headless-serve.js"


def add_arguments(ap):
    ap.add_argument("--build", required=True, help="full build, e.g. 12.2.0.71601; the install must match")
    ap.add_argument("--product", default="wowxptr", help="wow, wowt or wowxptr (default), see the install's .build.info")
    ap.add_argument("--wow", default=r"C:\Program Files (x86)\World of Warcraft", help="install root")
    ap.add_argument("--wowexport", default=os.environ.get("WOWEXPORT_SRC") or str(REPO_ROOT.parent / "wowexport-src"),
                    help="wow.export checkout (default: WOWEXPORT_SRC, else wowexport-src beside this repository)")
    ap.add_argument("--cache", default=str(Path.home() / ".cache" / "awowlab-game"))


def from_arguments(args):
    return GameFiles(args.build, args.cache, args.wow, args.product, args.wowexport)


class GameFiles:
    def __init__(self, build, cache, wow, product, wowexport):
        self.build, self.source = build, (wowexport, wow, product)
        self.dir = Path(cache) / build
        self.dir.mkdir(parents=True, exist_ok=True)
        self.tables, self.indexes, self.names = {}, {}, None
        self.server, self.lock, self.missing = None, threading.RLock(), {}

    def _start(self):
        log = open(self.dir / "server.log", "w", encoding="utf-8")
        self.server = subprocess.Popen(["node", str(SERVER), *self.source], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=log, text=True, encoding="utf-8")
        ready = self.server.stdout.readline().split("\t")
        if ready[0] != "ready":
            raise RuntimeError(f"could not open the WoW install, see {log.name}")
        if ready[1].strip() != self.build:
            raise RuntimeError(f"the install has build {ready[1].strip()}, not {self.build}")

    def _get(self, what, key, path):
        with self.lock:
            if path.exists():
                return path
            if (what, key) in self.missing:
                raise FileNotFoundError(self.missing[what, key])
            if self.server is None:
                self._start()
            part = path.with_suffix(".part")
            self.server.stdin.write(f"{what} {key} {part}\n")
            self.server.stdin.flush()
            answer = self.server.stdout.readline().rstrip("\n").split("\t")
            if answer[0] != "ok":
                if answer[0] != "err":
                    raise RuntimeError(f"the file server stopped, see {self.dir / 'server.log'}")
                self.missing[what, key] = f"{what} {key}: {answer[1]}"
                raise FileNotFoundError(self.missing[what, key])
            os.replace(part, path)
            return path

    def fetch_tables(self, names):
        for name in names:
            self.table_path(name)

    def table_path(self, name):
        return self._get("table", name, self.dir / f"{name}.csv")

    def _table(self, name):
        with self.lock:
            if name not in self.tables:
                with open(self.table_path(name), encoding="utf-8", newline="") as f:
                    reader = csv.reader(f)
                    self.tables[name] = (next(reader), list(reader))
            return self.tables[name]

    def rows(self, name, column=None, keep=None):
        """Rows of a table, optionally only those whose column is in keep."""
        header, data = self._table(name)
        if column is None:
            return (dict(zip(header, row)) for row in data)
        if (name, column) not in self.indexes:
            at, index = header.index(column), {}
            for i, row in enumerate(data):
                index.setdefault(int(row[at]), []).append(i)
            self.indexes[name, column] = index
        index = self.indexes[name, column]
        return [dict(zip(header, data[i])) for k in keep for i in index.get(k, ())]

    def by_id(self, name, ids):
        return {int(r["ID"]): r for r in self.rows(name, "ID", ids)}

    def file(self, fdid):
        return self._get("file", fdid, self.dir / f"{fdid}.bin").read_bytes()
