#!/usr/bin/env python3
"""Locate and download the baseline size report artifact for Build CI.

For pull requests and pushes to `dev`, this script:
1. Queries `dev` push runs of `build.yml` for the exact `base_sha` without
   filtering by overall workflow status (so unrelated job failures such as
   `hostauth (macos)` do not exclude a valid `size-report-<target>` artifact).
2. If the `base_sha` run is still queued or in progress and its
   `build (<target>)` job has not completed yet, polls at a fixed interval up
   to a bounded timeout until `size-report-<target>` becomes downloadable or
   the `build (<target>)` job finishes.
3. If no exact `base_sha` report is available, falls back to scanning recent
   `dev` push runs (regardless of overall workflow status) and downloads the
   newest non-expired `size-report-<target>` artifact.
4. Writes step outputs (`exact_baseline`, `baseline_sha`, `baseline_run_id`,
   `base_sha`, `note`, `warning`) to `--github-output` / `$GITHUB_OUTPUT`.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

ACTIVE_STATUSES = frozenset(
    {"queued", "in_progress", "waiting", "pending", "requested"}
)
DEFAULT_TIMEOUT_SECONDS = 240
DEFAULT_POLL_INTERVAL_SECONDS = 15
DEFAULT_RECENT_RUNS_LIMIT = 20


class GhError(RuntimeError):
    """Raised when a `gh` CLI invocation fails."""


def _short_sha(sha: str) -> str:
    return sha[:8] if sha else ""


def _is_valid_sha(sha: str | None) -> bool:
    return bool(sha) and set(sha) != {"0"}


def gh_api_json(endpoint: str) -> dict:
    """Call `gh api <endpoint>` and parse its JSON response."""
    result = subprocess.run(
        ["gh", "api", endpoint],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        stderr = (result.stderr or "").strip()
        raise GhError(f"gh api {endpoint} failed ({result.returncode}): {stderr}")
    try:
        return json.loads(result.stdout or "{}")
    except json.JSONDecodeError as exc:
        raise GhError(f"gh api {endpoint} returned invalid JSON: {exc}") from exc


def list_dev_push_runs(
    repo: str,
    workflow: str,
    *,
    head_sha: str | None = None,
    per_page: int = DEFAULT_RECENT_RUNS_LIMIT,
) -> list[dict]:
    """List `dev` push runs for `workflow` without filtering by overall status."""
    query = f"branch=dev&event=push&per_page={per_page}"
    if head_sha:
        query += f"&head_sha={head_sha}"
    endpoint = f"repos/{repo}/actions/workflows/{workflow}/runs?{query}"
    data = gh_api_json(endpoint)
    return list(data.get("workflow_runs") or [])


def list_run_artifacts(repo: str, run_id: int, artifact_name: str) -> list[dict]:
    """List artifacts matching `artifact_name` on a workflow run."""
    endpoint = (
        f"repos/{repo}/actions/runs/{run_id}/artifacts?name={artifact_name}&per_page=10"
    )
    data = gh_api_json(endpoint)
    return list(data.get("artifacts") or [])


def has_active_artifact(repo: str, run_id: int, artifact_name: str) -> bool:
    """Return True if `run_id` has a non-expired artifact named `artifact_name`."""
    for artifact in list_run_artifacts(repo, run_id, artifact_name):
        if artifact.get("name") == artifact_name and not artifact.get("expired", False):
            return True
    return False


def list_run_jobs(repo: str, run_id: int) -> list[dict]:
    """List jobs for a workflow run."""
    endpoint = f"repos/{repo}/actions/runs/{run_id}/jobs?per_page=100"
    data = gh_api_json(endpoint)
    return list(data.get("jobs") or [])


def find_build_job(jobs: list[dict], job_name: str) -> dict | None:
    """Find the job entry matching `job_name` (e.g. `build (f7)`)."""
    for job in jobs:
        if job.get("name") == job_name:
            return job
    return None


def download_artifact(
    repo: str, run_id: int, artifact_name: str, target: str, out_dir: str
) -> bool:
    """Download `artifact_name` from `run_id` into `out_dir` atomically."""
    os.makedirs(out_dir, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="size-baseline-") as tmp_dir:
        result = subprocess.run(
            [
                "gh",
                "run",
                "download",
                str(run_id),
                "--repo",
                repo,
                "--name",
                artifact_name,
                "--dir",
                tmp_dir,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode != 0:
            stderr = (result.stderr or "").strip()
            print(
                f"Failed to download {artifact_name} from run {run_id}: {stderr}",
                file=sys.stderr,
            )
            return False
        expected_json = os.path.join(tmp_dir, f"size-{target}.json")
        if not os.path.isfile(expected_json):
            print(
                f"Downloaded {artifact_name} from run {run_id}, but {expected_json} is missing.",
                file=sys.stderr,
            )
            return False
        for entry in os.listdir(out_dir):
            path = os.path.join(out_dir, entry)
            if os.path.isdir(path):
                shutil.rmtree(path)
            else:
                os.remove(path)
        for entry in os.listdir(tmp_dir):
            shutil.move(os.path.join(tmp_dir, entry), os.path.join(out_dir, entry))
    return True


def _try_download_from_runs(
    runs: list[dict],
    repo: str,
    artifact_name: str,
    target: str,
    out_dir: str,
) -> dict | None:
    """Return the first run from `runs` whose non-expired artifact downloads cleanly."""
    for run in runs:
        run_id = run.get("id")
        if not run_id:
            continue
        if has_active_artifact(repo, run_id, artifact_name):
            if download_artifact(repo, run_id, artifact_name, target, out_dir):
                return run
    return None


def _should_keep_waiting(
    runs: list[dict],
    repo: str,
    job_name: str,
    artifact_name: str,
    target: str,
    out_dir: str,
) -> tuple[bool, dict | None]:
    """Check whether any run for `base_sha` still has an unfinished build job.

    Returns `(keep_waiting, downloaded_run)`. If a build job just completed with
    `success` between the earlier artifact check and the job check, performs one
    immediate artifact re-check and returns `(False, run)` on success.
    """
    keep_waiting = False
    for run in runs:
        run_id = run.get("id")
        if not run_id:
            continue
        run_status = run.get("status", "")
        if run_status not in ACTIVE_STATUSES:
            continue
        jobs = list_run_jobs(repo, run_id)
        build_job = find_build_job(jobs, job_name)
        if build_job is None:
            print(
                f"Base run {run_id} is {run_status} and job '{job_name}' has not started yet; waiting."
            )
            keep_waiting = True
            continue
        job_status = build_job.get("status", "")
        job_conclusion = build_job.get("conclusion")
        if job_status in ACTIVE_STATUSES:
            print(
                f"Base run {run_id} job '{job_name}' is {job_status}; waiting for {artifact_name}."
            )
            keep_waiting = True
            continue
        print(
            f"Base run {run_id} job '{job_name}' already {job_status} "
            f"(conclusion: {job_conclusion or 'none'})."
        )
        if job_conclusion == "success" and has_active_artifact(
            repo, run_id, artifact_name
        ):
            if download_artifact(repo, run_id, artifact_name, target, out_dir):
                return False, run
    return keep_waiting, None


def _format_fallback_warning(
    *,
    event: str,
    target: str,
    base_sha: str,
    fallback_sha: str | None,
    fallback_run_id: int | None,
    reason: str,
) -> str:
    artifact_name = f"size-report-{target}"
    base_desc = (
        f"base commit `{_short_sha(base_sha)}`" if base_sha else "the base commit"
    )
    if fallback_run_id is not None:
        fallback_desc = (
            f"`{_short_sha(fallback_sha)}` (run `{fallback_run_id}`)"
            if fallback_sha
            else f"run `{fallback_run_id}`"
        )
        if event == "pull_request":
            return (
                f"Non-exact baseline: {reason} for {base_desc}. "
                f"Comparing against fallback `dev` build {fallback_desc} for information only; "
                f"`max_growth_bytes` was skipped because the baseline commit differs from "
                f"`base_sha`, while `min_free_flash_bytes` remains enforced."
            )
        return (
            f"Non-exact baseline: {reason} for {base_desc}. "
            f"Comparing against fallback `dev` build {fallback_desc}."
        )
    if event == "pull_request":
        return (
            f"Non-exact baseline: no `{artifact_name}` artifact was available for "
            f"{base_desc} or recent `dev` builds; `max_growth_bytes` was skipped while "
            f"`min_free_flash_bytes` remains enforced."
        )
    return f"No `{artifact_name}` artifact was available for {base_desc} or recent `dev` builds."


def resolve_baseline(
    *,
    repo: str,
    workflow: str,
    target: str,
    base_sha: str,
    event: str,
    out_dir: str,
    timeout: float = DEFAULT_TIMEOUT_SECONDS,
    poll_interval: float = DEFAULT_POLL_INTERVAL_SECONDS,
    recent_runs_limit: int = DEFAULT_RECENT_RUNS_LIMIT,
    sleep_fn=time.sleep,
    monotonic_fn=time.monotonic,
) -> dict[str, str]:
    """Resolve and download the baseline size report, returning step outputs."""
    artifact_name = f"size-report-{target}"
    job_name = f"build ({target})"
    clean_base_sha = base_sha if _is_valid_sha(base_sha) else ""
    fallback_reason = f"no `{artifact_name}` artifact was available"

    if clean_base_sha:
        deadline = monotonic_fn() + max(0.0, timeout)
        while True:
            try:
                runs = list_dev_push_runs(
                    repo, workflow, head_sha=clean_base_sha, per_page=10
                )
            except GhError as exc:
                print(f"Warning: {exc}", file=sys.stderr)
                remaining = deadline - monotonic_fn()
                if remaining <= 0:
                    fallback_reason = (
                        f"timed out querying `dev` runs for `{artifact_name}`"
                    )
                    break
                sleep_fn(min(poll_interval, remaining))
                continue

            if not runs:
                print(
                    f"No dev push run found for base commit {_short_sha(clean_base_sha)}."
                )
                fallback_reason = f"no `dev` push run was found"
                break

            try:
                exact_run = _try_download_from_runs(
                    runs, repo, artifact_name, target, out_dir
                )
            except GhError as exc:
                print(f"Warning: {exc}", file=sys.stderr)
                exact_run = None

            if exact_run is not None:
                run_id = exact_run["id"]
                run_sha = exact_run.get("head_sha") or clean_base_sha
                print(
                    f"Downloaded exact baseline {artifact_name} from run {run_id} "
                    f"(commit {_short_sha(run_sha)})."
                )
                return {
                    "exact_baseline": "true",
                    "baseline_sha": run_sha,
                    "baseline_run_id": str(run_id),
                    "base_sha": clean_base_sha,
                    "note": f"dev build {_short_sha(run_sha)} (run {run_id})",
                    "warning": "",
                }

            try:
                keep_waiting, late_run = _should_keep_waiting(
                    runs, repo, job_name, artifact_name, target, out_dir
                )
            except GhError as exc:
                print(f"Warning: {exc}", file=sys.stderr)
                keep_waiting, late_run = True, None

            if late_run is not None:
                run_id = late_run["id"]
                run_sha = late_run.get("head_sha") or clean_base_sha
                print(
                    f"Downloaded exact baseline {artifact_name} from run {run_id} "
                    f"(commit {_short_sha(run_sha)})."
                )
                return {
                    "exact_baseline": "true",
                    "baseline_sha": run_sha,
                    "baseline_run_id": str(run_id),
                    "base_sha": clean_base_sha,
                    "note": f"dev build {_short_sha(run_sha)} (run {run_id})",
                    "warning": "",
                }

            if not keep_waiting:
                print(
                    f"Base commit {_short_sha(clean_base_sha)} has no downloadable "
                    f"{artifact_name}; falling back to recent dev push runs."
                )
                break

            remaining = deadline - monotonic_fn()
            if remaining <= 0:
                print(
                    f"Timed out after {int(timeout)}s waiting for {artifact_name} on "
                    f"base commit {_short_sha(clean_base_sha)}; falling back to recent dev push runs."
                )
                fallback_reason = (
                    f"timed out after {int(timeout)}s waiting for `{artifact_name}`"
                )
                break
            sleep_fn(min(poll_interval, remaining))

    # Fallback: scan recent dev push runs regardless of overall workflow status
    # and pick the newest run containing a non-expired size-report-<target>.
    try:
        recent_runs = list_dev_push_runs(
            repo, workflow, head_sha=None, per_page=recent_runs_limit
        )
    except GhError as exc:
        print(f"Warning: {exc}", file=sys.stderr)
        recent_runs = []

    fallback_run = None
    for run in recent_runs:
        run_id = run.get("id")
        if not run_id:
            continue
        try:
            if has_active_artifact(repo, run_id, artifact_name):
                if download_artifact(repo, run_id, artifact_name, target, out_dir):
                    fallback_run = run
                    break
        except GhError as exc:
            print(f"Warning: {exc}", file=sys.stderr)
            continue

    if fallback_run is not None:
        run_id = fallback_run["id"]
        run_sha = fallback_run.get("head_sha") or ""
        if clean_base_sha and run_sha == clean_base_sha:
            print(
                f"Downloaded exact baseline {artifact_name} from run {run_id} "
                f"(commit {_short_sha(run_sha)})."
            )
            return {
                "exact_baseline": "true",
                "baseline_sha": run_sha,
                "baseline_run_id": str(run_id),
                "base_sha": clean_base_sha,
                "note": f"dev build {_short_sha(run_sha)} (run {run_id})",
                "warning": "",
            }
        sha_part = f" {_short_sha(run_sha)}" if run_sha else ""
        base_part = (
            f"; base commit {_short_sha(clean_base_sha)} had no size report"
            if clean_base_sha
            else ""
        )
        note = f"fallback dev build{sha_part} (run {run_id}{base_part})"
        warning = _format_fallback_warning(
            event=event,
            target=target,
            base_sha=clean_base_sha,
            fallback_sha=run_sha,
            fallback_run_id=run_id,
            reason=fallback_reason,
        )
        print(f"Using fallback baseline: {note}")
        return {
            "exact_baseline": "false",
            "baseline_sha": run_sha,
            "baseline_run_id": str(run_id),
            "base_sha": clean_base_sha,
            "note": note,
            "warning": warning,
        }

    print("No size report to compare with.")
    warning = _format_fallback_warning(
        event=event,
        target=target,
        base_sha=clean_base_sha,
        fallback_sha=None,
        fallback_run_id=None,
        reason=fallback_reason,
    )
    return {
        "exact_baseline": "false",
        "baseline_sha": "",
        "baseline_run_id": "",
        "base_sha": clean_base_sha,
        "note": "",
        "warning": warning,
    }


def write_github_output(path: str, outputs: dict[str, str]) -> None:
    """Write key=value outputs to the GitHub Actions output file."""
    with open(path, "a", encoding="utf-8") as fh:
        for key, value in outputs.items():
            clean = str(value).replace("\r", " ").replace("\n", " ")
            fh.write(f"{key}={clean}\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo", required=True, help="GitHub repo (owner/name)")
    parser.add_argument("--workflow", default="build.yml", help="Workflow filename")
    parser.add_argument("--target", required=True, help="Hardware target (e.g. f7)")
    parser.add_argument("--base-sha", default="", help="Expected base commit SHA")
    parser.add_argument("--event", default="", help="GitHub event name")
    parser.add_argument("--out-dir", default="size-baseline", help="Output directory")
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT_SECONDS,
        help="Max seconds to wait for an in-progress base build",
    )
    parser.add_argument(
        "--poll-interval",
        type=float,
        default=DEFAULT_POLL_INTERVAL_SECONDS,
        help="Seconds between status polls",
    )
    parser.add_argument(
        "--recent-runs-limit",
        type=int,
        default=DEFAULT_RECENT_RUNS_LIMIT,
        help="Number of recent dev push runs to scan on fallback",
    )
    parser.add_argument(
        "--github-output",
        default=os.environ.get("GITHUB_OUTPUT", ""),
        help="Path to $GITHUB_OUTPUT file",
    )
    args = parser.parse_args(argv)

    outputs = resolve_baseline(
        repo=args.repo,
        workflow=args.workflow,
        target=args.target,
        base_sha=args.base_sha,
        event=args.event,
        out_dir=args.out_dir,
        timeout=args.timeout,
        poll_interval=args.poll_interval,
        recent_runs_limit=args.recent_runs_limit,
    )
    if args.github_output:
        write_github_output(args.github_output, outputs)
    return 0


if __name__ == "__main__":
    sys.exit(main())
