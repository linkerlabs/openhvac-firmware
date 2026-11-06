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
from datetime import datetime, timezone
from pathlib import Path

from .artifacts import collect_brand_artifacts, write_global_release_manifest
from .colors import Colors, log_error, log_info, log_success, log_warn
from .composer import compose_target
from .config import (
    DEFAULT_ESPHOME_TAG,
    DIST_DIR,
    REPO_ROOT,
    VERSION_FILE,
    format_duration,
    get_available_boards,
    get_available_brands,
    get_build_timestamp,
    get_git_commit_hash,
    resolve_default_board,
    resolve_firmware_version,
)
from .docker_runner import check_docker_environment, run_esphome_in_docker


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
      - 'patch' : 1.0.0 -> 1.0.1
      - 'minor' : 1.0.0 -> 1.1.0
      - 'major' : 1.0.0 -> 2.0.0
      - or an explicit version string: '1.2.0', '1.2.0-rc1'
    """
    bump_lower = bump_type.lower()
    if bump_lower in ("patch", "minor", "major"):
        major, minor, patch, _ = parse_semver(current_ver)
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

    # Explicit version string passed
    major, minor, patch, pre = parse_semver(bump_type)
    return f"{major}.{minor}.{patch}" + (f"-{pre}" if pre else "")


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


def get_commits_since_last_tag() -> list[str]:
    """Gathers commit log messages since the previous release tag for changelog generation."""
    try:
        res = subprocess.run(
            ["git", "describe", "--tags", "--abbrev=0"],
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

        log_res = subprocess.run(
            ["git", "log", range_arg, "--oneline", "--no-merges", "-n", "30"],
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


def update_version_yaml(new_version: str) -> str:
    """Updates version in yaml/version.yaml and returns previous version for rollback."""
    vfile = VERSION_FILE
    if not vfile.exists():
        raise FileNotFoundError(f"Version file not found: {vfile}")

    content = vfile.read_text(encoding="utf-8")
    old_version_match = re.search(r'version:\s*["\']?([^"\']+)["\']?', content)
    old_version = old_version_match.group(1) if old_version_match else "unknown"

    updated = re.sub(
        r'(version:\s*["\']?)([^"\']+)(["\']?)',
        rf'\g<1>{new_version}\g<3>',
        content,
    )
    vfile.write_text(updated, encoding="utf-8")
    return old_version


def rollback_version_yaml(old_version: str) -> None:
    """Reverts yaml/version.yaml back to its previous version."""
    vfile = VERSION_FILE
    if vfile.exists() and old_version and old_version != "unknown":
        content = vfile.read_text(encoding="utf-8")
        updated = re.sub(
            r'(version:\s*["\']?)([^"\']+)(["\']?)',
            rf'\g<1>{old_version}\g<3>',
            content,
        )
        vfile.write_text(updated, encoding="utf-8")
        log_info(f"Reverted yaml/version.yaml back to '{old_version}'.")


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


def publish_github_release_local(
    version: str,
    tag_name: str,
    changelog: list[str],
    manifest_path: Path,
) -> bool:
    """
    Directly creates the GitHub release and streams all 8 binary assets
    using GitHub REST API and local credentials (zero external CLI dependencies).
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

    body = f"## OpenHVAC Firmware {tag_name}\n\n"
    if changelog:
        body += "### What's Changed\n"
        for item in changelog[:20]:
            body += f"* {item}\n"
    body += "\n---\n*Automated local build & verified release via OpenHVAC Toolchain.*"

    release_payload = json.dumps({
        "tag_name": tag_name,
        "target_commitish": "main",
        "name": f"OpenHVAC Firmware {tag_name}",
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

    # 3. Collect all binary files and manifests to upload
    files_to_upload = list(DIST_DIR.glob("**/*.bin"))
    if manifest_path.exists():
        files_to_upload.append(manifest_path)
    sha_file = DIST_DIR / "SHA256SUMS.txt"
    if sha_file.exists():
        files_to_upload.append(sha_file)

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
    dry_run: bool = False,
    allow_dirty: bool = False,
    target_board: str = None,
    tag: str = DEFAULT_ESPHOME_TAG,
) -> int:
    """
    Executes the automated release workflow:
      1. Pre-flight git hygiene & branch verification.
      2. Version resolution & atomic update in yaml/version.yaml.
      3. Full batch build across all brands with compile gating.
      4. Binary descriptor and SHA-256 verification.
      5. Automated changelog generation.
      6. Interactive user confirmation prompt.
      7. Git commit, annotated tag creation, and optional GitHub release.
    """
    check_docker_environment()

    # 1. Pre-flight Git Working Tree Checks
    branch = get_current_git_branch()
    if branch != "main" and not allow_dirty:
        log_warn(f"You are currently on branch '{branch}', not 'main'.")

    is_clean, dirty_details = check_git_status()
    if not is_clean and not allow_dirty and not dry_run:
        log_error("Cannot create release with uncommitted or untracked changes!")
        log_error("Please commit or stash your changes before running --release:")
        for line in dirty_details.splitlines():
            print(f"    {line}")
        print(f"\n{Colors.GRAY}Tip: Use --allow-dirty to bypass this check during testing.{Colors.RESET}")
        return 1

    current_version = resolve_firmware_version()
    try:
        new_version = bump_version(current_version, bump_type)
    except ValueError as e:
        log_error(str(e))
        return 1

    board = target_board or resolve_default_board()
    available_brands = get_available_brands()
    timestamp = get_build_timestamp()
    commit_hash = get_git_commit_hash()
    changelog = get_commits_since_last_tag()

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC Automated Release Pipeline{Colors.RESET}")
    print(f"Current Version  : {Colors.GRAY}v{current_version}{Colors.RESET}")
    print(f"Release Version  : {Colors.GREEN}v{new_version}{Colors.RESET} (bump: {bump_type})")
    print(f"Hardware Profile : {Colors.CYAN}{board}{Colors.RESET}")
    print(f"Git Branch       : {Colors.CYAN}{branch}{Colors.RESET} (commit: {commit_hash})")
    print(f"Target Brands    : {Colors.CYAN}{', '.join(available_brands)}{Colors.RESET}")
    print(f"Dry Run Mode     : {Colors.YELLOW if dry_run else Colors.GREEN}{dry_run}{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}\n")

    if changelog:
        print(f"{Colors.BOLD}Changelog Preview (commits since previous release):{Colors.RESET}")
        for item in changelog[:10]:
            print(f"  • {item}")
        if len(changelog) > 10:
            print(f"  ... and {len(changelog) - 10} more commits.")
        print()

    # 2. Update yaml/version.yaml
    old_ver = update_version_yaml(new_version)
    log_info(f"Updated yaml/version.yaml: v{current_version} -> v{new_version}")

    brand_manifests = []
    failed_brands = []
    import time
    pipeline_start = time.monotonic()

    # 3. Compilation Gate: Compile all brands
    try:
        for brand in available_brands:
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

    # If any brand failed, roll back version.yaml and exit
    if failed_brands:
        log_error(f"\n[ABORTED] Release compilation failed for: {', '.join(failed_brands)}")
        rollback_version_yaml(old_ver)
        return 1

    total_duration = time.monotonic() - pipeline_start

    # 4. Generate Global Manifest & embed Changelog
    write_global_release_manifest(brand_manifests)
    global_manifest_path = DIST_DIR / "release_manifest.json"
    if global_manifest_path.exists():
        try:
            mdata = json.loads(global_manifest_path.read_text(encoding="utf-8"))
            mdata["release_version"] = new_version
            mdata["changelog"] = changelog
            global_manifest_path.write_text(json.dumps(mdata, indent=2), encoding="utf-8")
        except Exception:
            pass

    log_success(f"All {len(brand_manifests)} brand targets compiled and validated in {format_duration(total_duration)}!")

    # 5. Handle Dry Run
    if dry_run:
        rollback_version_yaml(old_ver)
        log_success(f"[DRY RUN COMPLETE] Release v{new_version} validated successfully with 0 errors.")
        log_info("yaml/version.yaml reverted. No Git commits or tags were created.")
        return 0

    # 6. Interactive Human-in-the-Loop Confirmation
    print(f"\n{Colors.BOLD}{Colors.CYAN}Ready to finalize release v{new_version}?{Colors.RESET}")
    print(f"This will:")
    print(f"  1. Stage and commit {Colors.GREEN}yaml/version.yaml{Colors.RESET} (chore(release): v{new_version})")
    print(f"  2. Create annotated Git tag {Colors.GREEN}v{new_version}{Colors.RESET}")

    try:
        confirm = input(f"\nProceed with Git commit and tag for v{new_version}? [y/N]: ").strip().lower()
    except KeyboardInterrupt:
        confirm = "no"

    if confirm not in ("y", "yes"):
        rollback_version_yaml(old_ver)
        log_warn(f"Release cancelled by user. yaml/version.yaml reverted back to v{old_ver}.")
        return 0

    # 7. Git Commit & Tagging
    try:
        subprocess.run(["git", "add", str(VERSION_FILE)], cwd=REPO_ROOT, check=True)
        subprocess.run(
            ["git", "commit", "-m", f"chore(release): v{new_version}"],
            cwd=REPO_ROOT,
            check=True,
        )
        tag_msg = f"OpenHVAC Firmware Release v{new_version}\n\n"
        if changelog:
            tag_msg += "Changes:\n" + "\n".join(f"- {c}" for c in changelog[:15])

        subprocess.run(
            ["git", "tag", "-a", f"v{new_version}", "-m", tag_msg],
            cwd=REPO_ROOT,
            check=True,
        )
        log_success(f"Successfully committed and created Git tag 'v{new_version}'!")
    except subprocess.CalledProcessError as e:
        log_error(f"Git commit/tag operation failed: {e}")
        rollback_version_yaml(old_ver)
        return 1

    # 8. Push Release Commit on 'main' to Remote Origin (Without tags yet)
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
            print(f"You can push manually: git push origin main")

    # 9. Direct Local GitHub Release & Asset Upload (via GitHub REST API)
    # Upload assets BEFORE pushing the tag to prevent cloud CI race conditions!
    token_available = get_github_auth_token() is not None
    assets_uploaded = False
    if token_available and pushed_commit:
        try:
            upload_confirm = input(f"\nUpload local binaries & publish GitHub Release v{new_version} now? [Y/n]: ").strip().lower()
        except KeyboardInterrupt:
            upload_confirm = "no"

        if upload_confirm in ("y", "yes", ""):
            assets_uploaded = publish_github_release_local(
                version=new_version,
                tag_name=f"v{new_version}",
                changelog=changelog,
                manifest_path=global_manifest_path,
            )

    # 10. Push Release Tag to Origin (Triggering GitHub Actions only AFTER local assets are secured)
    if pushed_commit:
        tag_target = f"v{new_version}"
        log_info(f"Pushing release tag '{tag_target}' to remote origin...")
        try:
            subprocess.run(["git", "push", "origin", tag_target], cwd=REPO_ROOT, check=True)
            log_success(f"Pushed tag '{tag_target}' to origin!")
        except Exception as e:
            log_warn(f"Could not push tag: {e}")
            print(f"You can push tag manually: git push origin {tag_target}")

        if assets_uploaded:
            log_success("Cloud CI will recognize pre-uploaded assets and short-circuit (0 overlap)!")
        else:
            log_info("Tag pushed without local assets: Cloud CI fallback will compile and publish release automatically.")
    else:
        print(f"\n{Colors.GRAY}Tip: Once you push your commit and tag ('git push origin main --tags'), GitHub Actions will publish the release.{Colors.RESET}")

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.GREEN}{Colors.BOLD}Release v{new_version} Complete!{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}\n")

    return 0
