"""Deterministic tests for the launcher's owned memory guard. No real child."""

from types import SimpleNamespace
import unittest
from unittest.mock import patch

import MemoryGuard as guard
import OwnedAdmissionProcess as owned


class MemoryGuardTests(unittest.TestCase):
    def setUp(self):
        self.now = 0.0
        clock = lambda: self.now
        for module in (guard, owned):
            mock = patch.object(module, "_monotonic", clock)
            mock.start()
            self.addCleanup(mock.stop)
        self.handle = object()
        self.proc = SimpleNamespace(pid=12, _handle=self.handle, poll=lambda: None)
        self.monitor = guard.Monitor(self.proc, self.now)

    def api(self, *, host_delay=0.0, process_delay=0.0, during_process=None,
            private=8, available=35, commit=44):
        def host():
            self.now += host_delay
            return {"physical_total_bytes": 64 * guard.GIB,
                    "physical_available_bytes": available * guard.GIB,
                    "commit_limit_bytes": 96 * guard.GIB,
                    "commit_total_bytes": (96 - commit) * guard.GIB,
                    "commit_headroom_bytes": commit * guard.GIB}

        def process(handle):
            self.assertIs(handle, self.handle)
            finished = self.now + process_delay
            if during_process:
                during_process()
            self.now = finished
            return {"private_usage_bytes": private * guard.GIB,
                    "working_set_bytes": 3 * guard.GIB,
                    "kernel_peak_working_set_bytes": 3 * guard.GIB,
                    "kernel_peak_pagefile_usage_bytes": private * guard.GIB}

        return SimpleNamespace(host=host, process=process)

    def sample(self, at, worker="primary", **args):
        self.now = at
        self.monitor.sample(self.api(**args), worker, at)
        return self.monitor.samples[-1]

    def test_two_recorded_delays_with_standby(self):
        for duration in (0.968, 2.281):
            with self.subTest(duration=duration):
                self.now = 0.0
                self.monitor = guard.Monitor(self.proc, self.now)
                self.sample(0.0)

                def standby_samples():
                    at = guard.STANDBY_AFTER_SECONDS
                    while at < 0.1 + duration:
                        self.assertTrue(self.sample(at, "standby")["accepted"])
                        self.assertIsNone(self.monitor.status(self.now))
                        at += guard.POLL_SECONDS

                late = self.sample(0.1, process_delay=duration, during_process=standby_samples)
                self.assertFalse(late["accepted"])
                self.assertAlmostEqual(late["process_completed_monotonic"] -
                                       late["process_started_monotonic"], duration)
                self.assertIsNone(self.monitor.status(self.now))
                self.assertEqual(self.monitor.delayed_samples, 1)
                self.assertGreater(self.monitor.standby_samples, 1)
                self.assertTrue(self.sample(self.now + 0.1)["accepted"])

    def test_newer_start_wins_even_if_old_result_is_still_fresh(self):
        self.sample(0.0)
        late = self.sample(0.1, process_delay=0.25,
                           during_process=lambda: self.sample(0.25, "standby"))
        self.assertFalse(late["accepted"])
        self.assertEqual(self.monitor.latest["started_monotonic"], 0.25)

    def test_both_stale_with_healthy_and_strict_cutoffs(self):
        self.sample(0.0)
        self.assertIsNone(self.monitor.status(0.8))
        self.assertIn("telemetry lost", self.monitor.status(0.801)["reason"])
        self.assertFalse(self.sample(0.802, "standby")["accepted"])
        self.monitor = guard.Monitor(self.proc, self.now)
        self.sample(1.0, commit=23)
        self.assertIsNone(self.monitor.status(1.5))
        self.assertIn("telemetry lost", self.monitor.status(1.501)["reason"])

    def test_initial_owned_counters_required_by_half_second(self):
        self.assertIsNone(self.monitor.status(0.5))
        self.assertIn("telemetry lost", self.monitor.status(0.501)["reason"])

    def test_late_supervision_cannot_hide_a_blind_interval(self):
        self.sample(0.0)
        self.assertFalse(self.sample(0.81, "standby")["accepted"])
        self.assertIn("telemetry lost", self.monitor.status(self.now)["reason"])

    def test_publication_delay_cannot_make_old_counters_fresh(self):
        self.sample(0.0)
        # The APIs completed at .4, before the sample itself was too old.
        record = dict(self.monitor.latest, worker="standby", started_monotonic=0.1,
                      completed_monotonic=0.4, duration_seconds=0.3, accepted=False)
        with self.monitor.lock:
            self.monitor._publish(record, 0.65)
        self.assertFalse(record["accepted"])
        self.assertEqual(self.monitor.latest["started_monotonic"], 0.0)

    def test_slow_pressure_is_latched_after_a_healthy_standby_return(self):
        self.sample(0.0)
        late = self.sample(0.1, private=12, process_delay=0.6,
                           during_process=lambda: self.sample(0.25, "standby"))
        self.assertFalse(late["accepted"])
        self.assertEqual(self.monitor.status(self.now)["severity"], "soft")
        self.sample(0.71, "standby")
        self.assertEqual(self.monitor.status(self.now)["reason"], "memory pressure")
        self.sample(0.72, available=4, host_delay=0.62,
                    during_process=lambda: self.sample(1.2, "standby"))
        self.assertEqual(self.monitor.status(self.now)["severity"], "critical")

    def test_api_failure_and_worker_death_are_fail_closed(self):
        self.sample(0.0)
        invalid = self.sample(0.1, available=65)
        self.assertFalse(invalid["api_success"])
        self.assertIn("API failed", self.monitor.status(self.now)["reason"])
        self.monitor = guard.Monitor(self.proc, self.now)
        with patch.object(guard, "_api_factory", side_effect=SystemExit("test worker death")):
            self.monitor._run("standby")
        self.assertEqual(self.monitor.status(self.now)["reason"], "memory sampler failed")
        self.assertEqual(self.monitor.first_failure["worker"], "standby")

    def test_uses_retained_handle_and_queries_post_exit_peaks_once(self):
        self.proc.pid = 13
        self.sample(0.0, "standby")
        self.monitor.confirmed_exit = True
        api = self.api()
        with patch.object(api, "process", wraps=api.process) as process:
            self.monitor._collect_final_peaks(api)
            self.monitor._collect_final_peaks(api)
            process.assert_called_once_with(self.handle)

    def test_join_has_one_budget_and_detaches_receipt_data(self):
        self.sample(0.0)
        waits = []

        def blocked_join(timeout):
            waits.append(timeout)
            self.now += timeout

        self.monitor.workers = {
            name: SimpleNamespace(ident=1, is_alive=lambda: True, join=blocked_join)
            for name in ("primary", "standby")
        }
        report = self.monitor.stop_and_report(False)
        self.assertEqual(waits, [guard.JOIN_SECONDS, 0.0])
        self.assertTrue(report["sampler_cleanup_uncertain"])
        self.monitor.samples.clear()
        self.assertEqual(len(report["samples"]), 1)

    def test_owned_shutdown_preserves_first_reason_and_original_grace(self):
        for reason in ("owned memory telemetry lost beyond freshness bound", "memory pressure"):
            with self.subTest(reason=reason):
                self.now = 0.0
                run = owned._OwnedRun()
                run.arm()
                terminated = []
                self.proc.terminate = lambda: terminated.append(self.now)
                run.proc = self.proc
                dispatched = []
                run.close_dispatch = lambda: dispatched.append(self.now)
                run.memory = SimpleNamespace(status=lambda _: {"severity": "soft", "reason": reason})
                run.request_close("ordinary reason")
                self.now = 1.0
                run.service_deadlines()
                self.assertEqual(dispatched, [0.0])
                self.assertEqual(run.grace_deadline, 1.0 + guard.PRESSURE_GRACE_SECONDS)
                self.now = run.grace_deadline - 0.001
                run.service_deadlines()
                self.assertFalse(terminated)
                self.now = run.grace_deadline
                run.service_deadlines()
                self.assertEqual(terminated, [self.now])
                self.assertEqual(run.result["first_memory_stop"]["reason"], reason)
                self.assertEqual(run.result["termination_reason"], "memory guard grace expired: " + reason)


if __name__ == "__main__":
    unittest.main()
