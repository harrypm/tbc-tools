#!/usr/bin/env python3
# generate_release_notes.py
#
# Build a granular, commit-based changelog for a GitHub release from git
# history, grouped by component, with each change citing its commit hash.
#
# GitHub's releases/generate-notes API only lists merged pull requests and
# "New Contributors", which omits every direct commit pushed to the default
# branch. This script walks `git log PREVIOUS_TAG..RELEASE_TAG` and groups the
# actual commits so the release body reflects what really shipped.
#
# The GitHub API output is still fetched by the caller and passed in via
# --api-notes-file so the "New Contributors" section can be preserved (that
# part is genuinely useful and not reproducible from git alone).
#
# Above the changelog the notes carry a downloads box (a column per platform,
# a link per package found in --assets-dir, to where the release serves it) and the
# release's highlights, when docs/releases/<tag>/highlights.md exists: a
# hand-written summary with pictures, see docs/releases/README.md.
#
# Usage:
#   scripts/release/generate_release_notes.py \
#       --repo harrypm/tbc-tools \
#       --tag v3.2.4 \
#       --previous-tag v3.2.3 \
#       --api-notes-file /tmp/api-notes.md \
#       --assets-dir artifacts/release \
#       --highlights-dir docs/releases \
#       --output /tmp/release-notes.md
#
# Exit codes: 0 on success, non-zero on error.

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass, field
from typing import Optional


# Component buckets, in display order. The first matcher that accepts a
# subject wins, so order matters (put specific tool names before the generic
# CI/packaging and Other buckets).
COMPONENT_MATCHERS: list[tuple[str, "ComponentMatcher"]] = []


def register(name: str):
    def decorator(func: "ComponentMatcher") -> "ComponentMatcher":
        COMPONENT_MATCHERS.append((name, func))
        return func

    return decorator


ComponentMatcher = callable  # type alias


def _matches_any(subject: str, *needles: str) -> bool:
    lowered = subject.lower()
    return any(needle.lower() in lowered for needle in needles)


@register("tbc-analyse")
def _tbc_analyse(subject: str) -> bool:
    # Check tbc-analyse before ld-lds-converter so a commit that touches both
    # (e.g. "Add LDS Converter launcher to tbc-analyse Tools menu") lands in the
    # tbc-analyse bucket, which is where the change actually lives.
    # "ld-analyse" is still accepted so commits from before the rename keep
    # bucketing correctly.
    lowered = subject.lower()
    return "tbc-analyse" in lowered or "ld-analyse" in lowered or "ld analyse" in lowered


@register("ld-lds-converter")
def _ld_lds_converter(subject: str) -> bool:
    return "ld-lds-converter" in subject.lower() or "lds converter" in subject.lower()


@register("Other tools")
def _other_tools(subject: str) -> bool:
    return _matches_any(
        subject,
        "ld-decode",
        "ld-process",
        "ld-chroma",
        "efm-decoder",
        "efm-stacker",
        "efm-handler",
        "ld-discmap",
        "ld-dropout",
        "tbc-",
        "tbc/video",
        "vfs-verifier",
        "tbc-audio-align",
        "tbc-efm-handler",
        "vhs-decode",
        "cxadc",
        "domesday",
    )


@register("CI / packaging")
def _ci_packaging(subject: str) -> bool:
    return _matches_any(
        subject,
        "ci(",
        "release",
        "packaging",
        "vcpkg",
        "flake.nix",
        "flake",
        "workflow",
        "ci:",
        "build",
        "windows",
        "macos",
        "linux",
        "nix",
    )


def classify_component(subject: str) -> str:
    for name, matcher in COMPONENT_MATCHERS:
        try:
            if matcher(subject):
                return name
        except Exception:
            continue
    return "Other"


# Commits whose subjects are release-process noise and should not appear in the
# user-facing changelog.
NOISE_PATTERNS = [
    re.compile(r"^chore\(release\):\s*prepare", re.IGNORECASE),
    re.compile(r"^Merge pull request", re.IGNORECASE),
    re.compile(r"^Merge branch", re.IGNORECASE),
    re.compile(r"^Merge tag", re.IGNORECASE),
    re.compile(r"^chore:\s*bump version", re.IGNORECASE),
]


def is_noise(subject: str) -> bool:
    return any(pattern.match(subject.strip()) for pattern in NOISE_PATTERNS)


@dataclass
class Commit:
    sha: str
    subject: str
    component: str


@dataclass
class Changelog:
    release_tag: str
    previous_tag: Optional[str]
    repo: str
    commits_by_component: dict[str, list[Commit]] = field(default_factory=dict)
    truncated: bool = False


def run_git(args: list[str], cwd: Optional[str] = None) -> str:
    try:
        result = subprocess.run(
            ["git", *args],
            check=True,
            capture_output=True,
            text=True,
            cwd=cwd,
        )
    except subprocess.CalledProcessError as exc:
        sys.stderr.write(
            f"git {' '.join(args)} failed with exit {exc.returncode}:\n"
            f"{exc.stderr.strip()}\n"
        )
        raise
    return result.stdout


def collect_commits(
    release_tag: str,
    previous_tag: Optional[str],
    max_commits: int = 400,
    cwd: Optional[str] = None,
) -> list[Commit]:
    # %x09 is a TAB; we split on the first tab so subjects may contain colons.
    fmt = "%h%x09%s"
    if previous_tag:
        rev_range = f"{previous_tag}..{release_tag}"
    else:
        rev_range = release_tag

    raw = run_git(
        ["log", "--no-merges", f"--max-count={max_commits}", f"--pretty=format:{fmt}", rev_range],
        cwd=cwd,
    )

    commits: list[Commit] = []
    for line in raw.splitlines():
        if not line.strip():
            continue
        sha, _, subject = line.partition("\t")
        sha = sha.strip()
        subject = subject.strip()
        if not sha or not subject:
            continue
        if is_noise(subject):
            continue
        commits.append(Commit(sha=sha, subject=subject, component=classify_component(subject)))

    # Detect whether we hit the cap (would only matter for huge ranges).
    if previous_tag:
        total = int(
            run_git(["rev-list", "--no-merges", "--count", rev_range], cwd=cwd).strip() or "0"
        )
    else:
        total = int(
            run_git(["rev-list", "--no-merges", "--count", rev_range], cwd=cwd).strip() or "0"
        )

    truncated = total > max_commits
    return commits, truncated  # type: ignore[return-value]


# Component display order. "Other" and "Other tools" sort last.
def component_sort_key(name: str) -> tuple[int, str]:
    preferred = [
        "tbc-analyse",
        "ld-lds-converter",
        "Other tools",
        "CI / packaging",
        "Other",
    ]
    try:
        return (preferred.index(name), name)
    except ValueError:
        return (len(preferred), name)


def render_changelog(changelog: Changelog) -> str:
    lines: list[str] = []
    lines.append("## What's Changed")
    lines.append("")

    ordered_components = sorted(
        changelog.commits_by_component.keys(), key=component_sort_key
    )

    if not ordered_components:
        lines.append("_No user-facing commits detected in this range._")
        lines.append("")

    for component in ordered_components:
        commits = changelog.commits_by_component[component]
        if not commits:
            continue
        lines.append(f"### {component}")
        for commit in commits:
            # Escape backticks in the subject so inline code stays valid.
            safe_subject = commit.subject.replace("`", "'")
            lines.append(f"- {safe_subject} (`{commit.sha}`)")
        lines.append("")

    if changelog.truncated:
        lines.append(
            f"_Note: the changelog was truncated to the most recent "
            f"{len(sum(changelog.commits_by_component.values(), []))} non-merge commits; "
            f"see the full compare link below for the complete history._"
        )
        lines.append("")

    return "\n".join(lines)


def extract_new_contributors(api_notes: str) -> Optional[str]:
    """Pull the '## New Contributors' section out of GitHub's auto notes.

    The GitHub generate-notes output also includes a "**Full Changelog**" line,
    which this script regenerates itself; strip it from the extracted block so
    the final notes do not contain a duplicate compare link.
    """
    if not api_notes:
        return None
    match = re.search(
        r"(## New Contributors.*?)(?=\n## |\Z)",
        api_notes,
        flags=re.DOTALL,
    )
    if not match:
        return None
    block = match.group(1).strip()
    # Drop any trailing "**Full Changelog**" line the API appended after the
    # New Contributors section (it appears un-headed before EOF).
    block = re.sub(r"\*\*Full Changelog\*\*:.*$", "", block, flags=re.IGNORECASE).strip()
    return block if block else None


def render_full_changelog_link(repo: str, previous_tag: Optional[str], release_tag: str) -> str:
    if previous_tag:
        return (
            f"**Full Changelog**: https://github.com/{repo}/compare/"
            f"{previous_tag}...{release_tag}"
        )
    return f"**Full Changelog**: https://github.com/{repo}/commits/{release_tag}"


# The downloads table: one row per platform, one column per architecture.
# The minimum system each row names was read from the v3.3.3 packages:
# - macOS: every binary in both DMGs is built for macOS 14 or later.
# - Linux x86_64: the AppImage brings its own glibc, except the
#   tbc-video-export launcher, whose bundled Python needs glibc 2.28.
# - Linux arm64: that launcher's Python 3.12 and OpenSSL 3 come from
#   Ubuntu 24.04 and need glibc 2.38.
# - Windows: Qt 6 runs on Windows 10 and 11.
DOWNLOAD_PLATFORMS: list[tuple[str, str]] = [
    ("Windows", "Windows 10/11"),
    ("macOS", "macOS 14+"),
    ("Linux", "Linux (Ubuntu 20.04+, arm64: 24.04+)"),
]
DOWNLOAD_ARCHITECTURES: list[str] = [
    "x86_64 (Intel / AMD)",
    "arm64 (Apple Silicon / aarch64)",
    "Universal (Intel + Apple Silicon)",
]
# Package file name ending -> (platform, architecture column)
DOWNLOADS: dict[str, tuple[str, int]] = {
    "windows_x86_64.zip": ("Windows", 0),
    "windows_arm64.zip": ("Windows", 1),
    "macos_x86_64.dmg": ("macOS", 0),
    "macos_arm64.dmg": ("macOS", 1),
    "macos_universal.dmg": ("macOS", 2),
    "linux_x86_64.tar.xz": ("Linux", 0),
    "linux_arm64.tar.xz": ("Linux", 1),
}


def render_downloads(repo: str, release_tag: str, assets_dir: Optional[str]) -> Optional[str]:
    """The downloads table: a row per platform, a column per architecture.

    Each cell links the package by its file name; "-" marks a build the
    release does not have, so there are no dead links. A column no platform
    fills is left out.
    """
    if not assets_dir or not os.path.isdir(assets_dir):
        return None
    names = sorted(os.listdir(assets_dir))

    def link(name: str) -> str:
        return f"[{name}](https://github.com/{repo}/releases/download/{release_tag}/{name})"

    cells: dict[str, list[str]] = {
        platform: ["-"] * len(DOWNLOAD_ARCHITECTURES) for platform, _ in DOWNLOAD_PLATFORMS
    }
    for ending, (platform, column) in DOWNLOADS.items():
        name = f"tbc-tools_{release_tag}_{ending}"
        if name in names:
            names.remove(name)
            cells[platform][column] = link(name)
    rows = [(label, cells[platform]) for platform, label in DOWNLOAD_PLATFORMS if set(cells[platform]) != {"-"}]
    lines = ["## Downloads", ""]
    if rows:
        used = [c for c in range(len(DOWNLOAD_ARCHITECTURES)) if any(row[c] != "-" for _, row in rows)]
        lines += [
            "| Platform | " + " | ".join(DOWNLOAD_ARCHITECTURES[c] for c in used) + " |",
            "|---|" + "---|" * len(used),
        ]
        lines += [f"| {label} | " + " | ".join(row[c] for c in used) + " |" for label, row in rows]
    # anything the table does not know by name is still a download
    if names:
        lines += [""] + [f"* {link(name)}" for name in names]
    if len(lines) == 2:
        return None
    return "\n".join(lines)


def render_highlights(repo: str, release_tag: str, highlights_dir: Optional[str]) -> Optional[str]:
    """The release's hand-written highlights, with its pictures made to load.

    Read from <highlights_dir>/<tag>/highlights.md. A release body cannot
    reach files in the repository by relative path, so relative links and
    pictures are pointed at the same files in the tagged tree.
    """
    if not highlights_dir:
        return None
    folder = f"{highlights_dir.strip('/')}/{release_tag}"
    path = os.path.join(folder, "highlights.md")
    if not os.path.isfile(path):
        return None
    with open(path, "r", encoding="utf-8") as handle:
        text = handle.read().strip()
    base = f"https://raw.githubusercontent.com/{repo}/{release_tag}/{folder}/"
    text = re.sub(r"\]\((?![a-z]+:|#|/)([^)\s]+)\)", lambda m: f"]({base}{m.group(1)})", text)
    return text or None


def build_notes(
    repo: str,
    release_tag: str,
    previous_tag: Optional[str],
    api_notes: str,
    cwd: Optional[str] = None,
    assets_dir: Optional[str] = None,
    highlights_dir: Optional[str] = None,
) -> str:
    commits, truncated = collect_commits(release_tag, previous_tag, cwd=cwd)
    by_component: dict[str, list[Commit]] = {}
    for commit in commits:
        by_component.setdefault(commit.component, []).append(commit)

    changelog = Changelog(
        release_tag=release_tag,
        previous_tag=previous_tag,
        repo=repo,
        commits_by_component=by_component,
        truncated=truncated,
    )

    parts: list[str] = []
    for section in (
        render_downloads(repo, release_tag, assets_dir),
        render_highlights(repo, release_tag, highlights_dir),
    ):
        if section:
            parts += [section, ""]
    parts.append(render_changelog(changelog).rstrip())

    new_contributors = extract_new_contributors(api_notes)
    if new_contributors:
        parts.append("")
        parts.append(new_contributors)

    parts.append("")
    parts.append(render_full_changelog_link(repo, previous_tag, release_tag))
    parts.append("")  # trailing newline

    return "\n".join(parts)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate granular, commit-based release notes from git history."
    )
    parser.add_argument("--repo", required=True, help="OWNER/NAME of the GitHub repository.")
    parser.add_argument("--tag", required=True, help="Release tag being published (e.g. v3.2.4).")
    parser.add_argument(
        "--previous-tag",
        default=None,
        help="Previous release tag to diff from (e.g. v3.2.3). Omit for first release.",
    )
    parser.add_argument(
        "--api-notes-file",
        default=None,
        help="Path to GitHub releases/generate-notes API output, used to extract New Contributors.",
    )
    parser.add_argument(
        "--assets-dir",
        default=None,
        help="Directory holding the release packages, for the downloads table.",
    )
    parser.add_argument(
        "--highlights-dir",
        default=None,
        help="Repository-relative directory with <tag>/highlights.md (e.g. docs/releases).",
    )
    parser.add_argument("--output", required=True, help="Path to write the generated notes markdown.")
    parser.add_argument(
        "--cwd",
        default=None,
        help="Repository working directory. Defaults to the current directory.",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()

    api_notes = ""
    if args.api_notes_file and os.path.exists(args.api_notes_file):
        with open(args.api_notes_file, "r", encoding="utf-8") as handle:
            api_notes = handle.read()

    try:
        notes = build_notes(
            repo=args.repo,
            release_tag=args.tag,
            previous_tag=args.previous_tag,
            api_notes=api_notes,
            cwd=args.cwd,
            assets_dir=args.assets_dir,
            highlights_dir=args.highlights_dir,
        )
    except subprocess.CalledProcessError:
        return 1

    with open(args.output, "w", encoding="utf-8") as handle:
        handle.write(notes)

    sys.stdout.write(f"Wrote release notes to {args.output}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
