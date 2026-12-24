"""Host tests for .github/workflow_data/find_size_baseline.py."""

import importlib.util
import os
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

spec = importlib.util.spec_from_file_location(
    "find_size_baseline",
    os.path.join(ROOT, ".github", "workflow_data", "find_size_baseline.py"),
)
fsb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fsb)


class FakeClock:
    def __init__(self, start: float = 0.0):
        self.now = start
        self.sleeps: list[float] = []

    def monotonic(self) -> float:
        return self.now

    def sleep(self, seconds: float) -> None:
        self.sleeps.append(seconds)
        self.now += seconds


def _write_fake_download(out_dir: str, target: str = "f7", payload: str = "{}") -> bool:
    os.makedirs(out_dir, exist_ok=True)
    with open(
        os.path.join(out_dir, f"size-{target}.json"), "w", encoding="utf-8"
    ) as fh:
        fh.write(payload)
    return True


class FindSizeBaselineTests(unittest.TestCase):
    BASE_SHA = "e31d398da5a195c3e71d030d7cf3b63ca5dbaa09"
    OLDER_SHA = "11223344556677889900aabbccddeeff00112233"
    STALE_SHA = "deadbeef00112233445566778899aabbccddeeff"

    def test_waits_for_in_progress_base_run_and_downloads_exact_baseline(self):
        clock = FakeClock()
        poll_count = {"n": 0}

        def fake_list_runs(repo, workflow, *, head_sha=None, per_page=20):
            self.assertEqual(head_sha, self.BASE_SHA)
            return [
                {
                    "id": 51417540012,
                    "head_sha": self.BASE_SHA,
                    "status": "in_progress",
                    "conclusion": None,
                }
            ]

        def fake_has_artifact(repo, run_id, artifact_name):
            poll_count["n"] += 1
            # Artifact appears on the third poll.
            return poll_count["n"] >= 3

        def fake_list_jobs(repo, run_id):
            return [
                {"name": "build (f7)", "status": "in_progress", "conclusion": None},
                {"name": "hostauth (macos)", "status": "queued", "conclusion": None},
            ]

        def fake_download(repo, run_id, artifact_name, target, out_dir):
            self.assertEqual(run_id, 51417540012)
            return _write_fake_download(out_dir, target)

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(fsb, "list_dev_push_runs", side_effect=fake_list_runs),
            mock.patch.object(
                fsb, "has_active_artifact", side_effect=fake_has_artifact
            ),
            mock.patch.object(fsb, "list_run_jobs", side_effect=fake_list_jobs),
            mock.patch.object(fsb, "download_artifact", side_effect=fake_download),
        ):
            out = fsb.resolve_baseline(
                repo="calvingunther66/Flipware",
                workflow="build.yml",
                target="f7",
                base_sha=self.BASE_SHA,
                event="pull_request",
                out_dir=tmp,
                timeout=240,
                poll_interval=15,
                sleep_fn=clock.sleep,
                monotonic_fn=clock.monotonic,
            )

        self.assertEqual(out["exact_baseline"], "true")
        self.assertEqual(out["baseline_run_id"], "51417540012")
        self.assertEqual(out["baseline_sha"], self.BASE_SHA)
        self.assertEqual(out["warning"], "")
        self.assertIn("e31d398d", out["note"])
        self.assertIn("51417540012", out["note"])
        self.assertEqual(clock.sleeps, [15, 15])

    def test_uses_failed_workflow_run_when_base_sha_uploaded_size_report(self):
        clock = FakeClock()

        def fake_list_runs(repo, workflow, *, head_sha=None, per_page=20):
            self.assertEqual(head_sha, self.BASE_SHA)
            return [
                {
                    "id": 51417540012,
                    "head_sha": self.BASE_SHA,
                    "status": "completed",
                    "conclusion": "failure",
                }
            ]

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(fsb, "list_dev_push_runs", side_effect=fake_list_runs),
            mock.patch.object(fsb, "has_active_artifact", return_value=True),
            mock.patch.object(
                fsb,
                "download_artifact",
                side_effect=lambda r, i, a, t, d: _write_fake_download(d, t),
            ),
        ):
            out = fsb.resolve_baseline(
                repo="calvingunther66/Flipware",
                workflow="build.yml",
                target="f7",
                base_sha=self.BASE_SHA,
                event="pull_request",
                out_dir=tmp,
                sleep_fn=clock.sleep,
                monotonic_fn=clock.monotonic,
            )

        self.assertEqual(out["exact_baseline"], "true")
        self.assertEqual(out["baseline_run_id"], "51417540012")
        self.assertEqual(out["warning"], "")
        self.assertEqual(clock.sleeps, [])

    def test_stops_waiting_when_build_job_failed_and_falls_back_regardless_of_workflow_status(
        self,
    ):
        clock = FakeClock()

        def fake_list_runs(repo, workflow, *, head_sha=None, per_page=20):
            if head_sha == self.BASE_SHA:
                return [
                    {
                        "id": 600,
                        "head_sha": self.BASE_SHA,
                        "status": "in_progress",
                        "conclusion": None,
                    }
                ]
            # Fallback list: run 600 has no artifact; run 599 failed in hostauth
            # but has a valid artifact; run 598 is older and succeeded.
            return [
                {
                    "id": 600,
                    "head_sha": self.BASE_SHA,
                    "status": "in_progress",
                    "conclusion": None,
                },
                {
                    "id": 599,
                    "head_sha": self.OLDER_SHA,
                    "status": "completed",
                    "conclusion": "failure",
                },
                {
                    "id": 598,
                    "head_sha": self.STALE_SHA,
                    "status": "completed",
                    "conclusion": "success",
                },
            ]

        def fake_list_jobs(repo, run_id):
            return [
                {"name": "build (f7)", "status": "completed", "conclusion": "failure"},
                {
                    "name": "hostauth (macos)",
                    "status": "in_progress",
                    "conclusion": None,
                },
            ]

        def fake_has_artifact(repo, run_id, artifact_name):
            return run_id in (599, 598)

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(fsb, "list_dev_push_runs", side_effect=fake_list_runs),
            mock.patch.object(fsb, "list_run_jobs", side_effect=fake_list_jobs),
            mock.patch.object(
                fsb, "has_active_artifact", side_effect=fake_has_artifact
            ),
            mock.patch.object(
                fsb,
                "download_artifact",
                side_effect=lambda r, i, a, t, d: _write_fake_download(d, t),
            ),
        ):
            out = fsb.resolve_baseline(
                repo="calvingunther66/Flipware",
                workflow="build.yml",
                target="f7",
                base_sha=self.BASE_SHA,
                event="pull_request",
                out_dir=tmp,
                timeout=240,
                poll_interval=15,
                sleep_fn=clock.sleep,
                monotonic_fn=clock.monotonic,
            )

        self.assertEqual(clock.sleeps, [])
        self.assertEqual(out["exact_baseline"], "false")
        self.assertEqual(out["baseline_run_id"], "599")
        self.assertEqual(out["baseline_sha"], self.OLDER_SHA)
        self.assertIn("11223344", out["note"])
        self.assertIn("599", out["note"])
        self.assertIn("max_growth_bytes", out["warning"])
        self.assertIn("min_free_flash_bytes", out["warning"])
        self.assertIn("e31d398d", out["warning"])
        self.assertIn("11223344", out["warning"])

    def test_timeout_falls_back_and_skips_expired_artifacts(self):
        clock = FakeClock()

        def fake_list_runs(repo, workflow, *, head_sha=None, per_page=20):
            if head_sha == self.BASE_SHA:
                return [
                    {
                        "id": 700,
                        "head_sha": self.BASE_SHA,
                        "status": "queued",
                        "conclusion": None,
                    }
                ]
            return [
                {"id": 699, "head_sha": self.OLDER_SHA, "status": "completed"},
                {"id": 698, "head_sha": self.STALE_SHA, "status": "completed"},
            ]

        def fake_list_artifacts(repo, run_id, artifact_name):
            if run_id == 699:
                return [{"name": artifact_name, "expired": True}]
            if run_id == 698:
                return [{"name": artifact_name, "expired": False}]
            return []

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(fsb, "list_dev_push_runs", side_effect=fake_list_runs),
            mock.patch.object(fsb, "list_run_jobs", return_value=[]),
            mock.patch.object(
                fsb, "list_run_artifacts", side_effect=fake_list_artifacts
            ),
            mock.patch.object(
                fsb,
                "download_artifact",
                side_effect=lambda r, i, a, t, d: _write_fake_download(d, t),
            ),
        ):
            out = fsb.resolve_baseline(
                repo="calvingunther66/Flipware",
                workflow="build.yml",
                target="f7",
                base_sha=self.BASE_SHA,
                event="pull_request",
                out_dir=tmp,
                timeout=30,
                poll_interval=15,
                sleep_fn=clock.sleep,
                monotonic_fn=clock.monotonic,
            )

        self.assertEqual(clock.sleeps, [15, 15])
        self.assertEqual(out["exact_baseline"], "false")
        self.assertEqual(out["baseline_run_id"], "698")
        self.assertEqual(out["baseline_sha"], self.STALE_SHA)
        self.assertIn("timed out", out["warning"])
        self.assertIn("698", out["warning"])

    def test_no_reports_available_anywhere(self):
        clock = FakeClock()
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(fsb, "list_dev_push_runs", return_value=[]),
        ):
            out = fsb.resolve_baseline(
                repo="calvingunther66/Flipware",
                workflow="build.yml",
                target="f7",
                base_sha=self.BASE_SHA,
                event="pull_request",
                out_dir=tmp,
                sleep_fn=clock.sleep,
                monotonic_fn=clock.monotonic,
            )
        self.assertEqual(out["exact_baseline"], "false")
        self.assertEqual(out["baseline_run_id"], "")
        self.assertEqual(out["note"], "")
        self.assertIn("max_growth_bytes", out["warning"])
        self.assertIn("min_free_flash_bytes", out["warning"])

    def test_transient_api_error_retries_and_succeeds(self):
        clock = FakeClock()
        calls = {"n": 0}

        def fake_list_runs(repo, workflow, *, head_sha=None, per_page=20):
            calls["n"] += 1
            if calls["n"] == 1:
                raise fsb.GhError("HTTP 502 Bad Gateway")
            return [
                {
                    "id": 800,
                    "head_sha": self.BASE_SHA,
                    "status": "completed",
                    "conclusion": "success",
                }
            ]

        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(fsb, "list_dev_push_runs", side_effect=fake_list_runs),
            mock.patch.object(fsb, "has_active_artifact", return_value=True),
            mock.patch.object(
                fsb,
                "download_artifact",
                side_effect=lambda r, i, a, t, d: _write_fake_download(d, t),
            ),
        ):
            out = fsb.resolve_baseline(
                repo="calvingunther66/Flipware",
                workflow="build.yml",
                target="f7",
                base_sha=self.BASE_SHA,
                event="pull_request",
                out_dir=tmp,
                timeout=60,
                poll_interval=10,
                sleep_fn=clock.sleep,
                monotonic_fn=clock.monotonic,
            )

        self.assertEqual(out["exact_baseline"], "true")
        self.assertEqual(out["baseline_run_id"], "800")
        self.assertEqual(clock.sleeps, [10])

    def test_main_writes_github_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            gh_out = os.path.join(tmp, "github_output.txt")
            fake_result = {
                "exact_baseline": "true",
                "baseline_sha": self.BASE_SHA,
                "baseline_run_id": "51417540012",
                "base_sha": self.BASE_SHA,
                "note": "dev build e31d398d (run 51417540012)",
                "warning": "",
            }
            with mock.patch.object(fsb, "resolve_baseline", return_value=fake_result):
                code = fsb.main(
                    [
                        "--repo",
                        "calvingunther66/Flipware",
                        "--target",
                        "f7",
                        "--base-sha",
                        self.BASE_SHA,
                        "--event",
                        "pull_request",
                        "--out-dir",
                        tmp,
                        "--github-output",
                        gh_out,
                    ]
                )
            self.assertEqual(code, 0)
            with open(gh_out, encoding="utf-8") as fh:
                content = fh.read()
            self.assertIn("exact_baseline=true\n", content)
            self.assertIn("baseline_run_id=51417540012\n", content)
            self.assertIn("note=dev build e31d398d (run 51417540012)\n", content)


if __name__ == "__main__":
    unittest.main()
