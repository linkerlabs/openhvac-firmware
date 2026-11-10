"""Release management and automated semantic version tagging toolchain."""

import json
import os
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
from datetime import (
    datetime,
    timezone,
)
from pathlib import Path

from .artifacts import (
    collect_brand_artifacts,
    write_global_release_manifest,
)
from .colors import (
    Colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from .composer import compose_target
from .config import (
    DEFAULT_ESPHOME_TAG,
    DIST_DIR,
    RELEASE_MANIFEST_FILE,
    REPO_ROOT,
    VERSION_FILE,
    format_duration,
    get_available_boards,
    get_available_brands,
    get_available_experimental_brands,
    get_brand_version,
    get_build_timestamp,
    get_git_commit_hash,
    resolve_brand_file,
    resolve_default_board,
    resolve_firmware_version,
    set_brand_version,
)
from .docker_runner import (
    check_docker_environment,
    run_esphome_in_docker,
)


def parse_semver(version_str: str) -> tuple[int, int, int, str]:
    """Parses a semantic version string (e.g. '1.0.0', 'v1.2.3-rc1') into components."""
    clean = version_str.strip().lstrip("v")
    match = re.match(r"^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?$", clean)
    if not match:
        raise ValueError(f"Invalid Semantic Version format: '{version_str}' (expected X.Y.Z or X.Y.Z-prerelease)")
    major = int(match.group(1))
    minor = int(match.group(2))
    patch = int(match.group(3))
    prerelease = match.group(4) or ""
    return major, minor, patch, prerelease


def bump_version(current_ver: str, bump_type: str) -> str:
    """
    Computes new version given current version and bump type:
      - 'patch'      : 1.0.0 -> 1.0.1 (or 1.0.0-alpha.1 -> 1.0.0)
      - 'minor'      : 1.0.0 -> 1.1.0
      - 'major'      : 1.0.0 -> 2.0.0
      - 'alpha'      : 1.0.0 -> 1.0.0-alpha.1 (or 1.0.0-alpha.1 -> 1.0.0-alpha.2)
      - 'beta'       : 1.0.0 -> 1.0.0-beta.1 (or 1.0.0-alpha.1 -> 1.0.0-beta.1)
      - 'rc'         : 1.0.0 -> 1.0.0-rc.1
      - 'prerelease' : increments current pre-release, or defaults to alpha
      - or an explicit version string: '1.2.0', '1.0.0-alpha.1'
    """
    bump_lower = bump_type.lower()
    major, minor, patch, pre = parse_semver(current_ver)

    if bump_lower in ("patch", "minor", "major"):
        if pre:
            # Finalize pre-release to stable
            if bump_lower == "patch":
                return f"{major}.{minor}.{patch}"
            elif bump_lower == "minor":
                return f"{major}.{minor + 1}.0"
            elif bump_lower == "major":
                return f"{major + 1}.0.0"
        else:
            if bump_lower == "patch":
                patch += 1
            elif bump_lower == "minor":
                minor += 1
                patch = 0
            elif bump_lower == "major":
                major += 1
                minor = 0
                patch = 0
            return f"{major}.{minor}.{patch}"

    if bump_lower in ("alpha", "beta", "rc", "prerelease"):
        target_stage = "alpha" if bump_lower == "prerelease" else bump_lower
        if pre:
            m_pre = re.match(r"^([a-zA-Z]+)(?:[.-]?(\d+))?$", pre)
            curr_stage = m_pre.group(1).lower() if m_pre else "alpha"
            curr_num = int(m_pre.group(2)) if (m_pre and m_pre.group(2)) else 1
            if bump_lower == "prerelease":
                target_stage = curr_stage
            if curr_stage == target_stage:
                next_num = curr_num + 1
            else:
                next_num = 1
            return f"{major}.{minor}.{patch}-{target_stage}.{next_num}"
        else:
            # First pre-release for this version
            # If current version is unreleased genesis baseline 0.0.0, advance to initial 0.1.0 development milestone
            if major == 0 and minor == 0 and patch == 0:
                return f"0.1.0-{target_stage}.1"
            return f"{major}.{minor}.{patch}-{target_stage}.1"

    # Explicit version string passed
    exp_major, exp_minor, exp_patch, exp_pre = parse_semver(bump_type)
    return f"{exp_major}.{exp_minor}.{exp_patch}" + (f"-{exp_pre}" if exp_pre else "")


def check_git_status() -> tuple[bool, str]:
    """Verifies git working tree cleanliness."""
    try:
        res = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=5,
        )
        if res.returncode != 0:
            return False, f"Git status error: {res.stderr.strip()}"
        output = res.stdout.strip()
        if output:
            return False, output
        return True, ""
    except Exception as e:
        return False, str(e)


def get_current_git_branch() -> str:
    """Returns current git branch name."""
    try:
        res = subprocess.run(
            ["git", "rev-parse", "--abbrev-ref", "HEAD"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=3,
        )
        if res.returncode == 0:
            return res.stdout.strip()
    except Exception:
        pass
    return "unknown"


def get_commits_since_last_tag(brand: str | None = None) -> list[str]:
    """Gathers commit log messages since the previous release tag for changelog generation."""
    try:
        match_args = ["--match", f"{brand}/v*", "--match", f"{brand}-v*"] if brand else ["--match", "v*"]
        res = subprocess.run(
            ["git", "describe", "--tags", "--abbrev=0"] + match_args,
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=3,
        )
        if res.returncode == 0 and res.stdout.strip():
            prev_tag = res.stdout.strip()
            range_arg = f"{prev_tag}..HEAD"
        else:
            range_arg = "HEAD"

        cmd = ["git", "log", range_arg, "--oneline", "--no-merges", "-n", "30"]
        if brand:
            cmd += ["--", f"yaml/brands/{brand}.yaml", "yaml/services/", "components/"]

        log_res = subprocess.run(
            cmd,
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=5,
        )
        if log_res.returncode == 0 and log_res.stdout.strip():
            return [line.strip() for line in log_res.stdout.strip().splitlines() if line.strip()]
    except Exception:
        pass
    return []


def update_version_file(new_version: str) -> str:
    """Updates version in root ./VERSION file and returns previous version for rollback."""
    vfile = VERSION_FILE
    old_version = "1.0.0"
    if vfile.exists():
        old_version = vfile.read_text(encoding="utf-8").strip()

    vfile.write_text(f"{new_version.lstrip('v')}\n", encoding="utf-8")
    return old_version


def rollback_version_file(old_version: str) -> None:
    """Reverts root ./VERSION file back to its previous version."""
    vfile = VERSION_FILE
    if old_version and old_version != "unknown":
        vfile.write_text(f"{old_version.lstrip('v')}\n", encoding="utf-8")
        log_info(f"Reverted ./VERSION back to '{old_version}'.")


def get_github_auth_token() -> str | None:
    """
    Resolves GitHub access token using:
      1. GITHUB_TOKEN or GH_TOKEN environment variable.
      2. Git Credential Manager (git credential fill).
    """
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if token and token.strip():
        return token.strip()

    try:
        proc = subprocess.run(
            ["git", "credential", "fill"],
            input="protocol=https\nhost=github.com\n",
            text=True,
            capture_output=True,
            timeout=5,
        )
        if proc.returncode == 0:
            creds = dict(line.split("=", 1) for line in proc.stdout.splitlines() if "=" in line)
            pwd = creds.get("password")
            if pwd and (pwd.startswith("ghp_") or pwd.startswith("gho_") or pwd.startswith("github_pat_")):
                return pwd.strip()
    except Exception:
        pass

    return None


def get_github_repo_slug() -> tuple[str, str] | None:
    """
    Extracts (owner, repo) from git remote 'origin' URL.
    Handles:
      https://github.com/owner/repo.git
      git@github.com:owner/repo.git
    """
    try:
        proc = subprocess.run(
            ["git", "remote", "get-url", "origin"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            timeout=3,
        )
        if proc.returncode != 0:
            return None
        url = proc.stdout.strip()
        match = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?$", url)
        if match:
            return match.group(1), match.group(2)
    except Exception:
        pass
    return None


def create_github_pull_request(branch: str, base: str = "main") -> str | None:
    """
    Creates a GitHub Pull Request via GitHub REST API if credentials are present,
    or falls back to the canonical GitHub compare/create-PR web URL.
    """
    slug = get_github_repo_slug()
    if not slug:
        return None
    owner, repo = slug
    compare_url = f"https://github.com/{owner}/{repo}/compare/{base}...{branch}?expand=1"

    token = get_github_auth_token()
    if not token:
        return compare_url

    headers = {
        "Authorization": f"Bearer {token}",
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "OpenHVAC-Firmware-Toolchain",
    }
    api_url = f"https://api.github.com/repos/{owner}/{repo}/pulls"
    payload = json.dumps({
        "title": f"Merge {branch} into {base} for release",
        "head": branch,
        "base": base,
        "body": f"Automated release pre-flight: merge changes from `{branch}` into `{base}` before cutting firmware release.",
    }).encode("utf-8")

    try:
        req = urllib.request.Request(api_url, data=payload, headers=headers, method="POST")
        with urllib.request.urlopen(req, timeout=10) as resp:
            data = json.loads(resp.read().decode("utf-8"))
            return data.get("html_url") or compare_url
    except urllib.error.HTTPError as e:
        if e.code == 422:
            # A pull request may already exist: query existing open PRs
            try:
                get_url = f"{api_url}?head={owner}:{branch}&base={base}&state=open"
                get_req = urllib.request.Request(get_url, headers=headers)
                with urllib.request.urlopen(get_req, timeout=10) as resp:
                    prs = json.loads(resp.read().decode("utf-8"))
                    if prs and isinstance(prs, list) and len(prs) > 0:
                        return prs[0].get("html_url")
            except Exception:
                pass
    except Exception:
        pass

    return compare_url


def prompt_and_handle_pr(branch: str) -> None:
    """
    Validates that working tree changes are fully committed before offering
    to push the branch and open a Pull Request into main.
    """
    # 1. Enforce that all changes are committed
    is_clean, dirty_details = check_git_status()
    if not is_clean:
        log_error("Uncommitted changes detected in your working tree:")
        for line in dirty_details.splitlines():
            print(f"    {line}")
        log_error("\nPlease commit all changes before creating a Pull Request:")
        print(f"    git add . && git commit -m 'Your commit message'\n")
        return

    slug = get_github_repo_slug()
    owner, repo = slug if slug else ("linkerlabs", "openhvac-firmware")
    compare_url = f"https://github.com/{owner}/{repo}/compare/main...{branch}?expand=1"

    print(f"{Colors.BOLD}{Colors.CYAN}Would you like to open a Pull Request to merge '{branch}' into 'main'? [y/N]: {Colors.RESET}", end="")
    try:
        choice = input().strip().lower()
    except (KeyboardInterrupt, EOFError):
        choice = "no"

    if choice not in ("y", "yes"):
        log_info("Manual merge instructions:")
        print(f"    git checkout main\n    git merge {branch}\n")
        return

    # Push branch to remote
    log_info(f"Pushing branch '{branch}' to remote origin...")
    try:
        subprocess.run(["git", "push", "-u", "origin", branch], cwd=REPO_ROOT, check=True)
        log_success(f"Branch '{branch}' pushed to origin successfully!")
    except Exception as e:
        log_warn(f"Could not push branch automatically: {e}")
        print(f"You can push manually: git push -u origin {branch}")

    # Create or resolve PR
    log_info("Creating Pull Request on GitHub...")
    pr_url = create_github_pull_request(branch, "main") or compare_url
    print(f"\n{Colors.BOLD}{Colors.GREEN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
    print(f"{Colors.BOLD}Pull Request Ready:{Colors.RESET}")
    print(f"  {Colors.CYAN}{pr_url}{Colors.RESET}")
    print(f"{Colors.BOLD}{Colors.GREEN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")
    print(f"{Colors.BOLD}Next Steps:{Colors.RESET}")
    print(f"  1. Review & merge the PR on GitHub: {Colors.CYAN}{pr_url}{Colors.RESET}")
    print(f"  2. Switch to main:  {Colors.CYAN}git checkout main && git pull{Colors.RESET}")
    print(f"  3. Re-run release: {Colors.CYAN}python production/build_production.py --release alpha{Colors.RESET}\n")


def publish_github_release_local(
    version: str,
    tag_name: str,
    changelog: list[str],
    manifest_path: Path,
    brand: str | None = None,
) -> bool:
    """
    Directly creates the GitHub release and streams binary assets
    using GitHub REST API and local credentials (zero external CLI dependencies).
    Supports both fleet-wide (all brands) and brand-scoped releases (e.g. mitsubishi/v1.2.0).
    """
    slug = get_github_repo_slug()
    if not slug:
        log_warn("Could not determine GitHub repository owner/name from git remote origin.")
        return False
    owner, repo = slug

    token = get_github_auth_token()
    if not token:
        log_warn("No GitHub authentication token found in environment or Git Credential Manager.")
        log_info("Set GITHUB_TOKEN environment variable to enable direct release uploads.")
        return False

    headers = {
        "Authorization": f"Bearer {token}",
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "OpenHVAC-Firmware-Toolchain",
    }

    display_title = f"OpenHVAC {brand.title()} Firmware {tag_name}" if brand else f"OpenHVAC Firmware {tag_name}"
    body = f"## {display_title}\n\n"
    if brand:
        body += f"Target HVAC Brand: **{brand.upper()}**\n\n"
    if changelog:
        body += "### What's Changed\n"
        for item in changelog[:20]:
            body += f"* {item}\n"
    body += "\n---\n*Automated local build & verified release via OpenHVAC Toolchain.*"

    release_payload = json.dumps({
        "tag_name": tag_name,
        "target_commitish": "main",
        "name": display_title,
        "body": body,
        "draft": False,
        "prerelease": "-" in version,
    }).encode("utf-8")

    create_url = f"https://api.github.com/repos/{owner}/{repo}/releases"
    log_info(f"Connecting to GitHub REST API ({owner}/{repo})...")

    # 1. Check if release already exists
    release_id = None
    upload_url_template = None
    html_url = None

    try:
        get_req = urllib.request.Request(f"{create_url}/tags/{tag_name}", headers=headers)
        with urllib.request.urlopen(get_req, timeout=10) as resp:
            data = json.loads(resp.read().decode("utf-8"))
            release_id = data.get("id")
            upload_url_template = data.get("upload_url")
            html_url = data.get("html_url")
            log_info(f"Found existing GitHub Release for tag '{tag_name}' (ID: {release_id}).")
    except urllib.error.HTTPError as e:
        if e.code != 404:
            log_warn(f"GitHub API query notice: HTTP {e.code}")

    # 2. Create release if not exists
    if not release_id:
        try:
            req = urllib.request.Request(create_url, data=release_payload, headers=headers, method="POST")
            with urllib.request.urlopen(req, timeout=15) as resp:
                data = json.loads(resp.read().decode("utf-8"))
                release_id = data.get("id")
                upload_url_template = data.get("upload_url")
                html_url = data.get("html_url")
                log_success(f"Created GitHub Release '{tag_name}' (ID: {release_id})!")
        except urllib.error.HTTPError as e:
            err_body = e.read().decode("utf-8", errors="ignore")
            log_error(f"Failed to create GitHub release: HTTP {e.code} - {err_body}")
            return False

    if not upload_url_template:
        log_error("Could not obtain asset upload URL from GitHub.")
        return False

    # Extract base upload URL (remove {?name,label})
    base_upload_url = upload_url_template.split("{")[0]

    # 3. Collect binary files and manifests to upload
    files_to_upload = []
    if brand:
        brand_dir = DIST_DIR / brand
        if brand_dir.exists():
            files_to_upload.extend(brand_dir.glob("*.bin"))
            b_manifest = brand_dir / "manifest.json"
            if b_manifest.exists():
                files_to_upload.append(b_manifest)
            b_sha = brand_dir / "SHA256SUMS.txt"
            if b_sha.exists():
                files_to_upload.append(b_sha)
    else:
        files_to_upload = list(DIST_DIR.glob("**/*.bin"))

    if manifest_path.exists():
        files_to_upload.append(manifest_path)
    sha_file = DIST_DIR / "SHA256SUMS.txt"
    if sha_file.exists():
        files_to_upload.append(sha_file)

    # De-duplicate while preserving order
    seen_files = set()
    unique_files = []
    for fp in files_to_upload:
        if fp not in seen_files:
            seen_files.add(fp)
            unique_files.append(fp)
    files_to_upload = unique_files

    log_info(f"Uploading {len(files_to_upload)} release asset(s) directly to GitHub...")

    uploaded_count = 0
    for file_path in files_to_upload:
        filename = file_path.name
        log_info(f"  Uploading {filename} ({file_path.stat().st_size / 1024:.1f} KB)...")

        upload_url = f"{base_upload_url}?name={urllib.parse.quote(filename)}"
        upload_headers = dict(headers)
        upload_headers["Content-Type"] = "application/octet-stream"

        try:
            with open(file_path, "rb") as f:
                data_bytes = f.read()

            up_req = urllib.request.Request(upload_url, data=data_bytes, headers=upload_headers, method="POST")
            with urllib.request.urlopen(up_req, timeout=60) as up_resp:
                if up_resp.status in (200, 201):
                    uploaded_count += 1
        except urllib.error.HTTPError as e:
            if e.code == 422:
                # Asset already exists on release
                log_warn(f"    Asset '{filename}' already exists on release, skipped.")
                uploaded_count += 1
            else:
                log_warn(f"    Failed to upload {filename}: HTTP {e.code}")
        except Exception as e:
            log_warn(f"    Failed to upload {filename}: {e}")

    log_success(f"Successfully uploaded {uploaded_count}/{len(files_to_upload)} release assets to GitHub!")
    if html_url:
        print(f"\n{Colors.BOLD}{Colors.GREEN}GitHub Release Live URL:{Colors.RESET}")
        print(f"  {Colors.CYAN}{html_url}{Colors.RESET}\n")

    return True


def execute_release(
    bump_type: str,
    target_brand: str = "all",
    dry_run: bool = False,
    allow_dirty: bool = False,
    target_board: str = None,
    tag: str = DEFAULT_ESPHOME_TAG,
    yes: bool = False,
    push: bool | None = None,
    publish: bool | None = None,
) -> int:
    """
    Executes the automated release workflow for a specific brand or entire fleet:
      1. Pre-flight git hygiene & branch verification.
      2. Version resolution (brand-scoped or global) & atomic update.
      3. Gated compilation & binary descriptor verification.
      4. Changelog generation (scoped to brand commits or global).
      5. Interactive user confirmation prompt.
      6. Git commit & annotated tag creation (brand/vX.Y.Z or vX.Y.Z).
      7. Non-destructive manifest update & optional direct GitHub release upload.
    """
    check_docker_environment(tag)

    # 1. Pre-flight Branch & Git Working Tree Checks
    branch = get_current_git_branch()
    if branch != "main":
        if dry_run:
            log_warn(f"Simulating release on branch '{branch}' (dry-run mode). Official releases require 'main'.")
        else:
            log_error("CRITICAL: Official releases can ONLY be executed from the 'main' branch!")
            log_error(f"Current branch: '{branch}'\n")
            prompt_and_handle_pr(branch)
            return 1

    is_clean, dirty_details = check_git_status()
    if not is_clean and not allow_dirty and not dry_run:
        log_error("Cannot create release with uncommitted or untracked changes!")
        log_error("Please commit or stash your changes before running --release:")
        for line in dirty_details.splitlines():
            print(f"    {line}")
        print(f"\n{Colors.GRAY}Tip: Use --allow-dirty to bypass this check during testing.{Colors.RESET}")
        return 1

    # Resolve whether this is a single-brand release or fleet-wide
    available_brands = get_available_brands()
    available_exp = get_available_experimental_brands()
    is_single_brand = bool(target_brand and target_brand.lower() != "all")

    if is_single_brand:
        clean_brand = Path(target_brand).stem.lower()
        if clean_brand not in available_brands and clean_brand not in available_exp:
            log_error(f"Target release brand '{clean_brand}' not found in yaml/brands/ or yaml/experimental/!")
            return 1
        brands_to_release = [clean_brand]
        current_version = resolve_firmware_version(clean_brand)
        brand_yaml_path, _ = resolve_brand_file(clean_brand)
    else:
        clean_brand = None
        brands_to_release = available_brands
        current_version = resolve_firmware_version()
        brand_yaml_path = None

    try:
        new_version = bump_version(current_version, bump_type)
    except ValueError as e:
        log_error(str(e))
        return 1

    tag_name = f"{clean_brand}/v{new_version}" if is_single_brand else f"v{new_version}"
    commit_msg = f"chore(release): {clean_brand} v{new_version}" if is_single_brand else f"chore(release): v{new_version}"

    board = target_board or resolve_default_board()
    timestamp = get_build_timestamp()
    commit_hash = get_git_commit_hash()
    changelog = get_commits_since_last_tag(clean_brand)

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC Automated Release Pipeline{Colors.RESET}")
    print(f"Release Scope    : {Colors.CYAN}{clean_brand.upper() if is_single_brand else 'ALL PRODUCTION BRANDS'}{Colors.RESET}")
    print(f"Current Version  : {Colors.GRAY}v{current_version}{Colors.RESET}")
    print(f"Release Version  : {Colors.GREEN}v{new_version}{Colors.RESET} (bump: {bump_type})")
    print(f"Target Git Tag   : {Colors.GREEN}{tag_name}{Colors.RESET}")
    print(f"Hardware Profile : {Colors.CYAN}{board}{Colors.RESET}")
    print(f"Git Branch       : {Colors.CYAN}{branch}{Colors.RESET} (commit: {commit_hash})")
    print(f"Target Brands    : {Colors.CYAN}{', '.join(brands_to_release)}{Colors.RESET}")
    print(f"Dry Run Mode     : {Colors.YELLOW if dry_run else Colors.GREEN}{dry_run}{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}\n")

    if changelog:
        print(f"{Colors.BOLD}Changelog Preview (commits since previous release):{Colors.RESET}")
        for item in changelog[:10]:
            print(f"  • {item}")
        if len(changelog) > 10:
            print(f"  ... and {len(changelog) - 10} more commits.")
        print()

    # 2. Update Version in Authoritative Source
    if is_single_brand:
        old_ver = get_brand_version(clean_brand) or current_version
        set_brand_version(clean_brand, new_version)
        files_to_commit = [str(brand_yaml_path)]
        log_info(f"Updated {brand_yaml_path.name}: v{current_version} -> v{new_version}")

        def rollback_fn():
            set_brand_version(clean_brand, old_ver)
            log_info(f"Reverted {brand_yaml_path.name} back to '{old_ver}'.")
    else:
        old_ver = update_version_file(new_version)
        old_brand_versions = {b: (get_brand_version(b) or old_ver) for b in available_brands}
        files_to_commit = [str(VERSION_FILE)]
        for b in available_brands:
            set_brand_version(b, new_version)
            try:
                b_path, _ = resolve_brand_file(b)
                files_to_commit.append(str(b_path))
            except Exception:
                pass
        log_info(f"Updated ./VERSION and all {len(available_brands)} brand profiles: -> v{new_version}")

        def rollback_fn():
            rollback_version_file(old_ver)
            for b, prev in old_brand_versions.items():
                set_brand_version(b, prev)

    brand_manifests = []
    failed_brands = []
    import time
    pipeline_start = time.monotonic()

    # 3. Compilation Gate: Compile targeted brands
    try:
        for brand in brands_to_release:
            brand_start = time.monotonic()
            log_info(f"Composing configuration for {brand.upper()} on {board} (v{new_version})...")
            try:
                config_file = compose_target(brand, board, new_version, timestamp)
            except Exception as e:
                log_error(f"Failed to compose config for {brand}: {e}")
                failed_brands.append(brand)
                break

            log_info(f"Running compile on {brand} via ESPHome Docker ({tag})...")
            code = run_esphome_in_docker(config_file, "compile", tag)
            brand_duration = time.monotonic() - brand_start

            if code != 0:
                log_error(f"Build failed for brand '{brand}' with exit code {code} after {format_duration(brand_duration)}")
                failed_brands.append(brand)
                break

            manifest = collect_brand_artifacts(
                brand, board, new_version, timestamp, duration_seconds=round(brand_duration, 1)
            )
            brand_manifests.append(manifest)
            log_success(f"Brand '{brand}' compiled and packaged successfully into dist/{brand}/ in {format_duration(brand_duration)}")

    except (KeyboardInterrupt, Exception) as e:
        log_error(f"Release pipeline interrupted: {e}")
        failed_brands.append("interrupted")

    # If compilation failed, roll back and exit
    if failed_brands:
        log_error(f"\n[ABORTED] Release compilation failed for: {', '.join(failed_brands)}")
        rollback_fn()
        return 1

    total_duration = time.monotonic() - pipeline_start

    # 4. Generate/Merge Global Manifest & embed Changelog
    write_global_release_manifest(brand_manifests)
    global_manifest_path = RELEASE_MANIFEST_FILE
    if global_manifest_path.exists():
        try:
            mdata = json.loads(global_manifest_path.read_text(encoding="utf-8"))
            if is_single_brand:
                mdata.setdefault("brand_releases", {})[clean_brand] = {
                    "version": new_version,
                    "tag": tag_name,
                    "released_at": datetime.now(timezone.utc).isoformat(),
                    "changelog": changelog,
                }
            else:
                mdata["release_version"] = new_version
                mdata["changelog"] = changelog
            global_manifest_path.write_text(json.dumps(mdata, indent=2), encoding="utf-8")
        except Exception:
            pass

    log_success(f"All {len(brand_manifests)} brand targets compiled and validated in {format_duration(total_duration)}!")

    # 5. Handle Dry Run
    if dry_run:
        rollback_fn()
        log_success(f"[DRY RUN COMPLETE] Release {tag_name} validated successfully with 0 errors.")
        log_info("Source versions reverted. No Git commits or tags were created.")
        return 0

    # 6. Interactive Human-in-the-Loop Confirmation
    print(f"\n{Colors.BOLD}{Colors.CYAN}Ready to finalize release {tag_name}?{Colors.RESET}")
    print(f"This will:")
    print(f"  1. Stage and commit: {Colors.GREEN}{', '.join(files_to_commit)}{Colors.RESET} ({commit_msg})")
    print(f"  2. Create annotated Git tag: {Colors.GREEN}{tag_name}{Colors.RESET}")

    if yes:
        confirm = "yes"
        log_info(f"Auto-accepting release confirmation for {tag_name} (--yes flag).")
    else:
        try:
            confirm = input(f"\nProceed with Git commit and tag for {tag_name}? [y/N]: ").strip().lower()
        except KeyboardInterrupt:
            confirm = "no"

    if confirm not in ("y", "yes"):
        rollback_fn()
        log_warn(f"Release cancelled by user. Versions reverted back to v{old_ver}.")
        return 0

    # 7. Git Commit & Tagging
    try:
        for fpath in files_to_commit:
            subprocess.run(["git", "add", fpath], cwd=REPO_ROOT, check=True)

        subprocess.run(
            ["git", "commit", "-m", commit_msg],
            cwd=REPO_ROOT,
            check=True,
        )
        tag_title = f"OpenHVAC {clean_brand.title() if is_single_brand else 'Fleet'} Firmware Release {tag_name}"
        tag_msg = f"{tag_title}\n\n"
        if changelog:
            tag_msg += "Changes:\n" + "\n".join(f"- {c}" for c in changelog[:15])

        subprocess.run(
            ["git", "tag", "-a", tag_name, "-m", tag_msg],
            cwd=REPO_ROOT,
            check=True,
        )
        log_success(f"Successfully committed and created Git tag '{tag_name}'!")
    except subprocess.CalledProcessError as e:
        log_error(f"Git commit/tag operation failed: {e}")
        rollback_fn()
        return 1

    # 8. Push Release Commit on 'main' to Remote Origin (Without tags yet)
    if push is True:
        push_confirm = "yes"
    elif push is False:
        push_confirm = "no"
    elif yes:
        push_confirm = "no"
    else:
        try:
            push_confirm = input(f"\nPush release commit to origin main now? (git push origin main) [y/N]: ").strip().lower()
        except KeyboardInterrupt:
            push_confirm = "no"

    pushed_commit = False
    if push_confirm in ("y", "yes"):
        log_info("Pushing release commit to origin/main...")
        try:
            subprocess.run(["git", "push", "origin", "main"], cwd=REPO_ROOT, check=True)
            log_success("Pushed release commit to origin/main successfully!")
            pushed_commit = True
        except Exception as e:
            log_warn(f"Could not push commit to remote: {e}")
            print("You can push manually: git push origin main")

    # 9. Direct Local GitHub Release & Asset Upload (via GitHub REST API)
    token_available = get_github_auth_token() is not None
    assets_uploaded = False
    if token_available and pushed_commit:
        if publish is True:
            upload_confirm = "yes"
        elif publish is False:
            upload_confirm = "no"
        elif yes:
            upload_confirm = "yes"
        else:
            try:
                upload_confirm = input(f"\nUpload local binaries & publish GitHub Release {tag_name} now? [Y/n]: ").strip().lower()
            except KeyboardInterrupt:
                upload_confirm = "no"

        if upload_confirm in ("y", "yes", ""):
            assets_uploaded = publish_github_release_local(
                version=new_version,
                tag_name=tag_name,
                changelog=changelog,
                manifest_path=global_manifest_path,
                brand=clean_brand,
            )

    # 10. Push Release Tag to Origin
    if pushed_commit:
        log_info(f"Pushing release tag '{tag_name}' to remote origin...")
        try:
            subprocess.run(["git", "push", "origin", tag_name], cwd=REPO_ROOT, check=True)
            log_success(f"Pushed tag '{tag_name}' to origin!")
        except Exception as e:
            log_warn(f"Could not push tag: {e}")
            print(f"You can push tag manually: git push origin {tag_name}")

        if assets_uploaded:
            log_success(f"Release {tag_name} is now LIVE on GitHub with binary assets attached!")
        else:
            log_info(f"Tag {tag_name} pushed. You can manually trigger a cloud build via GitHub Actions if needed.")
    else:
        print(f"\n{Colors.GRAY}Tip: Once you push your commit and tag ('git push origin main --tags'), your release tag will be live.{Colors.RESET}")

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.GREEN}{Colors.BOLD}Release {tag_name} Complete!{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}\n")

    return 0
