"""Prepare a Ladybird release for local review without moving the seven branch."""

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path
from urllib.request import urlopen

REPOSITORY = "LadybirdBrowser/ladybird"
REMOTE = f"https://github.com/{REPOSITORY}.git"
PIN = Path("Seven/upstream.json")


def git(*args):
    return subprocess.run(["git", *args], check=True, stdout=subprocess.PIPE,
                          encoding="utf-8", errors="replace").stdout.strip()


def version_key(tag):
    if not re.fullmatch(r"[0-9]{4}\.[0-9]{1,2}\.[0-9]+", tag):
        raise ValueError(f"Invalid release version {tag!r}")
    return tuple(map(int, tag.split(".")))


def published_version(requested):
    if requested:
        version_key(requested)
    endpoint = f"tags/{requested}" if requested else "latest"
    with urlopen(f"https://api.github.com/repos/{REPOSITORY}/releases/{endpoint}", timeout=30) as response:
        release = json.load(response)
    tag = release["tag_name"]
    version_key(tag)
    if release["draft"] or not release["published_at"] or (requested and requested != tag):
        raise ValueError("Expected a published Ladybird release")
    return tag


def release_commit(tag):
    ref = f"refs/tags/{tag}"
    refs = {name: sha for sha, name in (line.split() for line in
            git("ls-remote", "--tags", REMOTE, ref, ref + "^{}").splitlines())}
    if ref not in refs:
        raise ValueError(f"Missing official tag {tag}")
    return refs.get(ref + "^{}", refs[ref])


def prepare(pin, tag, target):
    if git("branch", "--show-current") != "seven":
        raise ValueError("Start the update on branch seven")
    if git("status", "--porcelain", "--untracked-files=no") or not git("ls-files", "--", str(PIN)):
        raise ValueError("Save tracked changes and commit the Seven tooling before updating")
    for marker in ("MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "rebase-apply", "rebase-merge", "sequencer"):
        if Path(git("rev-parse", "--git-path", marker)).exists():
            raise ValueError("Finish the current Git operation first")
    base = pin["commit"]
    if release_commit(pin["version"]) != base:
        raise ValueError("Previous release no longer matches the pinned commit")
    git("merge-base", "--is-ancestor", base, "HEAD")
    ref = f"refs/tags/{tag}"
    git("fetch", "--no-tags", REMOTE, f"{ref}:{ref}")
    if git("rev-parse", ref + "^{commit}") != target:
        raise ValueError("Release tag changed during fetch")
    if git("merge-base", "HEAD", target) == target:
        raise ValueError("Release already in history. Check the baseline pin.")

    # Only changes relative to the previous release belong to Seven.
    # Preflight conflicts before changing the index or switching branches.
    tree = git("merge-tree", "--write-tree", f"--merge-base={base}", "HEAD", target).splitlines()[0]
    branch = f"update/ladybird-{tag}"
    git("switch", "-c", branch)
    if git("merge-base", base, target) == base:
        git("merge", "--no-overwrite-ignore", "--no-ff", "--no-commit", target)
    else:
        # Keep both parents but replace Git's implicit common ancestor with
        # the pinned baseline when constructing the actual merge result.
        git("merge", "--no-ff", "--no-commit", "-s", "ours", target)
        git("read-tree", "-m", "-u", "HEAD", tree)
    if git("write-tree") != tree:
        raise ValueError("Unexpected merge result. Inspect the index before continuing.")
    pin.update(version=tag, commit=target)
    PIN.write_text(json.dumps(pin, indent=2) + "\n", encoding="utf-8", newline="\n")
    git("add", "--", str(PIN))
    print(f"Prepared {branch}. Review git diff --cached {target}, build and test before committing.")


def run(action, requested):
    pin = json.loads(PIN.read_text(encoding="utf-8"))
    if pin["repository"] != REPOSITORY or not re.fullmatch("[0-9a-f]{40}", pin["commit"]):
        raise ValueError("Invalid upstream pin")
    current = pin["version"]
    version_key(current)
    tag = published_version(requested)
    target = release_commit(tag)
    print(f"Seven baseline {current} ({pin['commit']})\nLadybird release {tag} ({target})")
    if tag == current:
        if target != pin["commit"]:
            raise ValueError("Published tag no longer matches the pinned commit")
        print("Already at this release.")
        return
    if version_key(tag) <= version_key(current):
        raise ValueError("Refusing to downgrade the release")
    if action == "update":
        prepare(pin, tag, target)
    else:
        print(f"Update available. Run Upstream.ps1 update -Version {tag}")


if __name__ == "__main__":
    os.chdir(Path(__file__).resolve().parents[2])
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["check", "update"])
    parser.add_argument("--version")
    args = parser.parse_args()
    try:
        run(args.action, args.version)
    except subprocess.CalledProcessError as error:
        print(error.stdout, error, file=sys.stderr)
        sys.exit(1)
    except (KeyError, ValueError, OSError) as error:
        sys.exit(str(error))
