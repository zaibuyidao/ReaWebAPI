"""Check the official Cockos SDK or vendor an explicitly selected commit."""
import argparse
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools import api_reference, native_registry
from tools.version import ROOT, source_version

UPSTREAM = "https://github.com/justinfrankel/reaper-sdk"
VENDOR = ROOT / "src/vendor/reaper-sdk"
SOURCE = "source.json"
FUNCTIONS = "reaper_plugin_functions.h"
REPORT = "sdk-changes.json"
REQUIRED = {FUNCTIONS, "reaper_plugin.h", "LICENSE"}


def write_json(path, value):
    path.write_bytes((json.dumps(value, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))


def source_record(commit, directory):
    files = sorted(directory.iterdir())
    if any(not file.is_file() or file.is_symlink() for file in files):
        raise ValueError(f"Expected regular SDK files in {directory}")
    if not REQUIRED <= {file.name for file in files}:
        raise ValueError(f"Missing required headers or license in {directory}")
    return {"repository": UPSTREAM, "commit": commit,
            "sha256": {file.name: sha256(file.read_bytes()).hexdigest() for file in files}}


def current_source(vendor):
    source = json.loads((vendor / SOURCE).read_bytes())
    commit = source.get("commit", "") if isinstance(source, dict) else ""
    if not isinstance(commit, str):
        raise ValueError("Invalid SDK commit in source.json")
    if not re.fullmatch(r"[0-9a-f]{40}", commit) or source != source_record(commit, vendor / "sdk"):
        raise ValueError("Vendored SDK files differ from source.json")
    return source


def git(*args, cwd=ROOT):
    env = {**os.environ, "GIT_TERMINAL_PROMPT": "0"}
    return subprocess.run(["git", *args], cwd=cwd, env=env, capture_output=True,
                          check=True, timeout=60).stdout


def latest_commit():
    lines = git("ls-remote", "--symref", "--exit-code", f"{UPSTREAM}.git", "HEAD").decode("utf-8").splitlines()
    head = [line.split("\t", 1)[0] for line in lines if line.endswith("\tHEAD")]
    refs = [line.removeprefix("ref: ") for line in head if line.startswith("ref: refs/heads/")]
    commits = [line for line in head if re.fullmatch(r"[0-9a-f]{40}", line)]
    if len(refs) != 1 or len(commits) != 1:
        raise ValueError("Could not resolve the Cockos SDK default branch and commit")
    return refs[0], commits[0]


def fetch_headers(commit, work, directory):
    with tempfile.TemporaryDirectory(dir=work, prefix="upstream-") as repo:
        git("init", "--bare", "--quiet", cwd=repo)
        git("fetch", "--quiet", "--no-tags", "--depth=1", f"{UPSTREAM}.git", commit, cwd=repo)
        if git("rev-parse", "FETCH_HEAD^{commit}", cwd=repo).decode().strip() != commit:
            raise ValueError("The fetched SDK revision differs from the requested commit")
        directory.mkdir()
        for entry in git("ls-tree", "-z", f"{commit}:sdk", cwd=repo).split(b"\0"):
            if not entry:
                continue
            metadata, name = entry.decode("utf-8").split("\t", 1)
            mode, _, blob = metadata.split()
            if name == "LICENSE" or name.endswith(".h"):
                if mode not in {"100644", "100755"} or not re.fullmatch(r"[\w.-]+", name, re.ASCII):
                    raise ValueError(f"Unexpected SDK header entry: {name}")
                (directory / name).write_bytes(git("cat-file", "blob", blob, cwd=repo))


def file_changes(before, after):
    return {"added": sorted(after.keys() - before.keys()),
            "removed": sorted(before.keys() - after.keys()),
            "changed": sorted(name for name in before.keys() & after.keys() if before[name] != after[name])}


def report_changes(before, after, previous, candidate):
    def signature_keys(entries):
        return {name: re.findall(r"\w+|[^\w\s]", entry["signature"]) for name, entry in entries.items()}

    diff = file_changes(signature_keys(before), signature_keys(after))
    return {"from": previous["commit"], "to": candidate["commit"],
            "files": file_changes(previous["sha256"], candidate["sha256"]),
            "added": {name: after[name]["signature"] for name in diff["added"]},
            "removed": {name: before[name]["signature"] for name in diff["removed"]},
            "signatureChanged": {name: {"before": before[name]["signature"], "after": after[name]["signature"]}
                                 for name in diff["changed"]}}


def coverage(entries, before, changes):
    rows = {}
    for name, entry in entries.items():
        previous = before.get(name)
        if previous is None:
            change = "added"
        elif name in changes["signatureChanged"]:
            change = "signature-changed"
        elif any(entry.get(key) != previous.get(key) for key in entry.keys() | previous.keys()
                 if key not in {"sdkLine", "signature"}):
            change = "contract-changed"
        else:
            change = "unchanged"
        rows[name] = {"signature": entry["signature"], "sdkLine": entry["sdkLine"],
                      "registered": entry["reason"] is None, "reason": entry["reason"],
                      "contract": entry.get("constraint"), "extraGrant": entry.get("extraGrant", 0),
                      "parameters": entry.get("parameters", []), "sdkChange": change, "hosts": {}}
    return {"sdkCommit": changes["to"], "scope": "SDK declaration review. Host execution is unverified.",
            "platforms": {}, "fixtureResults": {}, "apis": rows}


class RestoreError(RuntimeError):
    pass


@contextmanager
def staging(parent):
    path = Path(tempfile.mkdtemp(prefix=".sdk-update-", dir=parent))
    try:
        yield path
    except RestoreError:
        raise
    except BaseException:
        shutil.rmtree(path)
        raise
    else:
        shutil.rmtree(path)


def install(replacements):
    started = []
    try:
        for source, target, backup in replacements:
            started.append((source, target, backup))
            if target.exists():
                target.replace(backup)
            source.replace(target)
    except BaseException:
        for source, target, backup in reversed(started):
            try:
                if not source.exists() and target.exists():
                    target.replace(source)
                if backup.exists():
                    backup.replace(target)
            except OSError as error:
                raise RestoreError(f"Could not restore {target}. Staged data and backups remain under "
                                   f"{source.parent} and {backup.parent}.") from error
        raise


def report_directory(vendor, output):
    output = output.resolve()
    if output == vendor or vendor in output.parents:
        raise ValueError("Choose an output directory outside the vendored SDK")
    output.mkdir(parents=True, exist_ok=True)
    return output


def fetch_candidate(commit, work, previous):
    sdk = work / "sdk"
    fetch_headers(commit, work, sdk)
    candidate = source_record(commit, sdk)
    if commit == previous["commit"] and candidate != previous:
        raise ValueError("The vendored SDK differs from the official files for its recorded commit")
    return candidate


def check_latest(output, *, vendor=VENDOR):
    vendor = vendor.resolve()
    previous = current_source(vendor)
    ref, commit = latest_commit()
    output = report_directory(vendor, output)
    with staging(output) as work:
        before = native_registry.signatures(vendor / "sdk" / FUNCTIONS)
        candidate = fetch_candidate(commit, work, previous)
        entries = native_registry.signatures(work / "sdk" / FUNCTIONS)
        changes = report_changes(before, entries, previous, candidate)
        changes["upstream"] = {"repository": UPSTREAM, "ref": ref}
        report = work / REPORT
        write_json(report, changes)
        if current_source(vendor) != previous:
            raise ValueError("The vendored SDK changed during this check. Run the command again.")
        report.replace(output / REPORT)
    return changes


def update(commit, output, *, vendor=VENDOR, dry_run=False):
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("Specify a full 40-character official commit SHA")
    vendor = vendor.resolve()
    previous = current_source(vendor)
    before = native_registry.inventory(vendor / "sdk" / FUNCTIONS)
    output = report_directory(vendor, output)
    with staging(vendor.parent) as work, staging(output) as review:
        sdk_header = work / "sdk" / FUNCTIONS
        candidate = fetch_candidate(commit, work, previous)
        entries = native_registry.inventory(sdk_header)
        changes = report_changes(before, entries, previous, candidate)
        native_registry.generate(entries, review)
        version, revision = source_version(), api_reference.revision_id()
        api_reference.build(review, version, revision, sdk_header=sdk_header)
        api_reference.checked(review, version, revision)
        write_json(review / SOURCE, candidate)
        write_json(review / REPORT, changes)
        write_json(review / "sdk-functional-coverage.json", coverage(entries, before, changes))
        generated = [(file, output / file.name, review / ("previous-" + file.name))
                     for file in sorted(review.iterdir())]
        if any(target.is_symlink() or (target.exists() and not target.is_file()) for _, target, _ in generated):
            raise ValueError("An output artifact would replace a directory or symbolic link")
        lock = vendor.parent / f".{vendor.name}.update.lock"
        with lock.open("x"):
            pass
        try:
            if current_source(vendor) != previous:
                raise ValueError("The vendored SDK changed during this update. Run the command again.")
            if candidate != previous and not dry_run:
                write_json(work / SOURCE, candidate)
                generated.extend([(work / "sdk", vendor / "sdk", work / "previous-sdk"),
                                  (work / SOURCE, vendor / SOURCE, work / "previous-source.json")])
            install(generated)
        finally:
            lock.unlink()
    return changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("commit", nargs="?", type=str.lower, help="Full 40-character commit SHA")
    mode.add_argument("--check-latest", action="store_true", help="Compare the official default branch and write only a report")
    parser.add_argument("--output", type=Path, help="Output directory (default: build/sdk-check or build/sdk-update)")
    parser.add_argument("--dry-run", action="store_true", help="Generate review artifacts without replacing vendored files")
    args = parser.parse_args()
    output = args.output or ROOT / ("build/sdk-check" if args.check_latest else "build/sdk-update")
    try:
        if args.check_latest:
            changes = check_latest(output)
        else:
            changes = update(args.commit, output, dry_run=args.dry_run)
    except subprocess.CalledProcessError as error:
        message = (error.stderr or b"").decode("utf-8", errors="replace").strip()
        parser.exit(1, (message or str(error)) + "\n")
    except (ValueError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\n")
    if args.check_latest:
        print(f"Official default branch {changes['upstream']['ref']}")
    print(f"SDK {changes['from']} -> {changes['to']}")
    for kind, names in changes["files"].items():
        print(f"SDK files {kind} ({len(names)})" + (" " + ", ".join(names) if names else ""))
    for label, field in [("Added", "added"), ("Removed", "removed"), ("Signature changed", "signatureChanged")]:
        names = changes[field]
        print(f"{label} ({len(names)})" + (" " + ", ".join(names) if names else ""))
    for change in changes["signatureChanged"].values():
        print(f"  - {change['before']}\n  + {change['after']}")
    print(output.resolve() / REPORT)
    if args.check_latest and changes["from"] != changes["to"]:
        print(f"To apply the reviewed commit, run python tools/update_reaper_sdk.py {changes['to']}")


if __name__ == "__main__":
    main()
