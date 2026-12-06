#!/usr/bin/env python3
"""Read-only JH2 migration preflight. Run against the restored JH2 app tree, not /."""
import argparse
import os
import re
import sys
from collections import Counter
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import urlsplit, unquote

OLD_HOSTS = ("141.148.12.165", "10.0.0.49", "oracle-home-dev", "jason-home-vnic")
CODE = {".js", ".mjs", ".cjs", ".ts", ".tsx", ".html", ".htm", ".css", ".py", ".sh",
        ".yaml", ".yml", ".json", ".conf", ".toml", ".ini", ".service", ".env"}
SKIP = {".git", "node_modules", "__pycache__", "animations", "backups", "backup",
        "cache", "logs", "uploads", "media", "thumbnails", "models"}
MAX_BYTES = 4 * 1024 * 1024

class Scripts(HTMLParser):
    def __init__(self):
        super().__init__()
        self.urls = []
    def handle_starttag(self, tag, attrs):
        if tag == "script":
            src = dict(attrs).get("src")
            if src:
                self.urls.append(src)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", type=Path, help="Restored JH2 app directory")
    p.add_argument("--public-base", default="/jason-home-2/")
    p.add_argument("--old-host", action="append", default=[], help="Additional obsolete host token")
    args = p.parse_args()
    root = args.root.resolve()
    if not root.is_dir() or root == Path("/") or root == Path("/root"):
        p.error("Use a specific restored application directory")
    if not args.public_base.startswith("/") or not args.public_base.endswith("/"):
        p.error("Public base must start and end with /")
    counts = Counter()
    findings = []
    tokens = tuple(dict.fromkeys((*OLD_HOSTS, *args.old_host)))
    for directory, subdirs, filenames in os.walk(root, followlinks=False):
        subdirs[:] = sorted(d for d in subdirs if d not in SKIP and not (Path(directory)/d).is_symlink())
        for name in sorted(filenames):
            f = Path(directory) / name
            if f.is_symlink():
                continue
            if f.suffix.lower() in {".db", ".sqlite", ".sqlite3", ".db-wal", ".sqlite-wal"}:
                counts["database_candidates"] += 1
                continue
            if f.suffix.lower() not in CODE and name != "Dockerfile" and not name.startswith(".env"):
                continue
            counts["code_candidates"] += 1
            rel = f.relative_to(root)
            try:
                if f.stat().st_size > MAX_BYTES:
                    counts["oversize_unscanned"] += 1
                    findings.append(("UNSCANNED", str(rel), 0, "size limit"))
                    continue
                data = f.read_text(encoding="utf-8")
            except (OSError, UnicodeError):
                counts["read_errors"] += 1
                findings.append(("UNSCANNED", str(rel), 0, "unreadable"))
                continue
            counts["scanned"] += 1
            for no, line in enumerate(data.splitlines(), 1):
                for token in tokens:
                    if token.lower() in line.lower():
                        findings.append(("LEGACY_HOST_REVIEW", str(rel), no, token))
            if f.suffix.lower() not in {".html", ".htm"}:
                continue
            counts["html_pages"] += 1
            parser = Scripts()
            parser.feed(data)
            for src in parser.urls:
                try:
                    u = urlsplit(src)
                except ValueError:
                    findings.append(("SCRIPT_REVIEW", str(rel), 0, "malformed script URL"))
                    continue
                if u.scheme or u.netloc or not u.path:
                    continue
                path = unquote(u.path)
                if path.startswith(args.public_base):
                    # Public URL maps to the directory containing this HTML page.
                    candidate = f.parent / path[len(args.public_base):]
                elif path.startswith("/"):
                    findings.append(("SCRIPT_REVIEW", str(rel), 0, "root-relative script route"))
                    continue
                else:
                    candidate = f.parent / path
                resolved = candidate.resolve()
                if not resolved.is_relative_to(root) or not resolved.is_file():
                    findings.append(("SCRIPT_REVIEW", str(rel), 0, "local script unresolved"))
    for kind, path, line, reason in findings:
        # Do not print configuration lines or credentials.
        print(f"{kind} {path}:{line} [{reason}]")
    for key, value in sorted(counts.items()):
        print(f"{key}={value}")
    print(f"findings={len(findings)}")
    if not counts["scanned"] or not counts["html_pages"]:
        print("BLOCKED: application tree or HTML pages not located")
        return 2
    print("Review findings; this is not a live service or database integrity test.")
    return 1 if findings else 0

if __name__ == "__main__":
    sys.exit(main())
