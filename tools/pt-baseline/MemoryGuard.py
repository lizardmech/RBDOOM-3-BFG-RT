"""Bounded memory telemetry for one explicitly invoked owned admission child.

Importing is inert. No process search/open/termination or file writes occur here.
Polling is not an allocation fence. All byte thresholds use GiB = 2**30.
"""
import copy
import datetime
import math
import os
import threading
import time

GIB = 1 << 30
POLL_SECONDS = 0.100
STANDBY_AFTER_SECONDS = 0.250
STALE_SECONDS = 0.500
SUSTAINED_LOSS_SECONDS = 0.800
PRESSURE_GRACE_SECONDS = 2.0
START_PHYSICAL_BYTES = 12 * GIB
START_COMMIT_BYTES = 24 * GIB
SOFT_PRIVATE_BYTES = 12 * GIB
SOFT_PHYSICAL_BYTES = 6 * GIB
SOFT_COMMIT_BYTES = 12 * GIB
CRITICAL_PRIVATE_BYTES = 14 * GIB
CRITICAL_PHYSICAL_BYTES = 4 * GIB
CRITICAL_COMMIT_BYTES = 8 * GIB
MAX_SAMPLES = 2402
JOIN_SECONDS = 0.5

_monotonic = time.monotonic


def policy():
    """Fresh JSON value; callers cannot mutate module thresholds."""
    return {"gib_bytes": GIB, "poll_target_seconds": POLL_SECONDS,
            "stale_after_seconds": STALE_SECONDS,
            "standby_after_seconds": STANDBY_AFTER_SECONDS,
            "sustained_loss_after_seconds": SUSTAINED_LOSS_SECONDS,
            "pressure_grace_seconds": PRESSURE_GRACE_SECONDS,
            "start_min_available_physical_bytes": START_PHYSICAL_BYTES,
            "start_min_commit_headroom_bytes": START_COMMIT_BYTES,
            "soft_min_private_usage_bytes": SOFT_PRIVATE_BYTES,
            "soft_max_available_physical_bytes": SOFT_PHYSICAL_BYTES,
            "soft_max_commit_headroom_bytes": SOFT_COMMIT_BYTES,
            "critical_min_private_usage_bytes": CRITICAL_PRIVATE_BYTES,
            "critical_max_available_physical_bytes": CRITICAL_PHYSICAL_BYTES,
            "critical_max_commit_headroom_bytes": CRITICAL_COMMIT_BYTES,
            "sample_limit": MAX_SAMPLES, "sampler_join_seconds": JOIN_SECONDS}


def _utc():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def _finite(value):
    return isinstance(value, (float, int)) and not isinstance(value, bool) and math.isfinite(value)


def _nonnegative(value):
    return type(value) is int and value >= 0


class MemoryPreflightError(RuntimeError):
    def __init__(self, receipt):
        self.receipt = receipt
        super().__init__("Fresh memory start gate failed; no process may be created: "
                         + ", ".join(receipt["reasons"]))


class _WindowsAPI:
    """Queries only host counters and an already retained process handle."""
    def __init__(self):
        if os.name != "nt":
            raise RuntimeError("Memory counters require Windows")
        import ctypes
        from ctypes import wintypes
        self.ctypes = ctypes
        size = ctypes.c_size_t

        class PerformanceInfo(ctypes.Structure):
            _fields_ = [("cb", wintypes.DWORD),
                        *[(name, size) for name in (
                            "CommitTotal", "CommitLimit", "CommitPeak", "PhysicalTotal",
                            "PhysicalAvailable", "SystemCache", "KernelTotal", "KernelPaged",
                            "KernelNonpaged", "PageSize")],
                        ("HandleCount", wintypes.DWORD), ("ProcessCount", wintypes.DWORD),
                        ("ThreadCount", wintypes.DWORD)]

        class ProcessMemoryCountersEx(ctypes.Structure):
            _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD),
                        *[(name, size) for name in (
                            "PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
                            "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
                            "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage",
                            "PrivateUsage")]]

        self.PerformanceInfo = PerformanceInfo
        self.ProcessMemoryCountersEx = ProcessMemoryCountersEx
        self.psapi = ctypes.WinDLL("psapi", use_last_error=True)
        self.psapi.GetPerformanceInfo.argtypes = [ctypes.POINTER(PerformanceInfo), wintypes.DWORD]
        self.psapi.GetPerformanceInfo.restype = wintypes.BOOL
        self.psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE,
                                                   ctypes.POINTER(ProcessMemoryCountersEx),
                                                   wintypes.DWORD]
        self.psapi.GetProcessMemoryInfo.restype = wintypes.BOOL

    def host(self):
        c = self.ctypes
        p = self.PerformanceInfo()
        p.cb = c.sizeof(p)
        if not self.psapi.GetPerformanceInfo(c.byref(p), p.cb):
            raise c.WinError(c.get_last_error())
        page = int(p.PageSize)
        return {"page_size": page, "physical_total_pages": int(p.PhysicalTotal),
                "physical_available_pages": int(p.PhysicalAvailable),
                "commit_total_pages": int(p.CommitTotal), "commit_limit_pages": int(p.CommitLimit),
                "physical_total_bytes": int(p.PhysicalTotal) * page,
                "physical_available_bytes": int(p.PhysicalAvailable) * page,
                "commit_total_bytes": int(p.CommitTotal) * page,
                "commit_limit_bytes": int(p.CommitLimit) * page,
                "commit_headroom_bytes": max(0, int(p.CommitLimit) - int(p.CommitTotal)) * page}

    def process(self, handle):
        c = self.ctypes
        p = self.ProcessMemoryCountersEx()
        p.cb = c.sizeof(p)
        if not self.psapi.GetProcessMemoryInfo(handle, c.byref(p), p.cb):
            raise c.WinError(c.get_last_error())
        return {"private_usage_bytes": int(p.PrivateUsage),
                "working_set_bytes": int(p.WorkingSetSize),
                "kernel_peak_working_set_bytes": int(p.PeakWorkingSetSize),
                "kernel_peak_pagefile_usage_bytes": int(p.PeakPagefileUsage)}


_api_factory = _WindowsAPI


def _check_host(value):
    keys = ("physical_total_bytes", "physical_available_bytes", "commit_total_bytes",
            "commit_limit_bytes", "commit_headroom_bytes")
    if not isinstance(value, dict) or any(not _nonnegative(value.get(k)) for k in keys):
        raise ValueError("invalid host byte counters")
    if (value["physical_available_bytes"] > value["physical_total_bytes"]
            or value["commit_total_bytes"] > value["commit_limit_bytes"]
            or value["commit_headroom_bytes"] != value["commit_limit_bytes"] - value["commit_total_bytes"]):
        raise ValueError("inconsistent host byte counters")
    return value


def _check_process(value):
    keys = ("private_usage_bytes", "working_set_bytes", "kernel_peak_working_set_bytes",
            "kernel_peak_pagefile_usage_bytes")
    if not isinstance(value, dict) or any(not _nonnegative(value.get(k)) for k in keys):
        raise ValueError("invalid retained-handle byte counters")
    return value


def preflight():
    """Fresh authoritative start receipt; caller must not create on failure.

    The process helper calls this after setup and locked authorization/input
    checks, immediately before its only Popen. No separate UserRun memory
    receipt is required. This receipt neither authorizes a run nor guarantees later RAM.
    """
    start = _monotonic()
    receipt = {"schema": "enpro-memory-preflight-v1", "recorded_utc": _utc(),
               "started_monotonic": start, "reasons": [], "passed": False}
    try:
        host = _check_host(_api_factory().host())
        end = _monotonic()
        receipt.update(host=host, completed_monotonic=end, duration_seconds=end - start)
        if not _finite(start) or not _finite(end) or end < start or end - start > STALE_SECONDS:
            receipt["reasons"].append("host sample failed freshness <=500ms")
        if host["physical_available_bytes"] < START_PHYSICAL_BYTES:
            receipt["reasons"].append("available physical below12GiB")
        if host["commit_headroom_bytes"] < START_COMMIT_BYTES:
            receipt["reasons"].append("system commit headroom below24GiB")
    except Exception as error:
        receipt.update(completed_monotonic=_monotonic(), error=repr(error)[:512])
        receipt["reasons"].append("host counter API failed or invalid")
    receipt["passed"] = not receipt["reasons"]
    if not receipt["passed"]:
        raise MemoryPreflightError(receipt)
    return receipt


def classify(sample):
    """Inclusive live thresholds; current PrivateUsage is not a kernel peak."""
    h, p = sample["host"], sample["process"]
    critical, soft = [], []
    for reasons, private, physical, commit in (
            (critical, CRITICAL_PRIVATE_BYTES, CRITICAL_PHYSICAL_BYTES, CRITICAL_COMMIT_BYTES),
            (soft, SOFT_PRIVATE_BYTES, SOFT_PHYSICAL_BYTES, SOFT_COMMIT_BYTES)):
        if p["private_usage_bytes"] >= private:
            reasons.append("own current PrivateUsage")
        if h["physical_available_bytes"] <= physical:
            reasons.append("host available physical")
        if h["commit_headroom_bytes"] <= commit:
            reasons.append("host commit headroom")
    return critical, soft


class Monitor:
    """Two daemon samplers share one receipt; deadline thread only reads snapshots.

    Strong self.proc retains the exact Popen/handle across every API call and
    even a blocked sampler's bounded-join timeout. We never close that handle.
    A sampler timeout is reported as unconfirmed cleanup, not a completed join.
    No sampler/host query/file IO is performed under the state lock.
    """
    def __init__(self, proc, origin):
        self.proc = proc
        self.origin = origin
        self.lock = threading.Lock()
        self.stopping = threading.Event()
        self.workers = {
            worker: threading.Thread(target=self._run, args=(worker,),
                                     name=f"OwnedAdmissionMemory-{worker}", daemon=True)
            for worker in ("primary", "standby")
        }
        self.confirmed_exit = False
        self.latest = None
        self.latest_primary_start = origin
        self.standby_samples = 0
        self.in_flight = {}
        self.last_delayed_samples = {}
        self.first_failure = None
        self.first_pressure = None
        self.first_critical = None
        self.samples = []
        self.sample_attempts = 0
        self.dropped_samples = 0
        self.final_query_claimed = False
        self.final_peaks = {"available": False, "reason": "no post-exit query completed"}
        self.min_physical = None
        self.min_commit = None
        self.max_private = None
        self.max_visibility_age = 0.0
        self.recovered_gaps = 0
        self.delayed_samples = 0
        # If creation itself returned only after the stale bound, that missed
        # interval cannot be repaired by a later fresh sample.
        if _monotonic() - origin > STALE_SECONDS:
            self.first_failure = {"reason": "creation interval exceeded500ms without owned counters",
                                  "monotonic": _monotonic()}

    def start(self):
        for thread in self.workers.values():
            thread.start()

    def _append(self, record):
        # Called with lock held. Full buffers never disable policy evaluation.
        self.sample_attempts += 1
        if len(self.samples) < MAX_SAMPLES:
            self.samples.append(record)
        else:
            self.dropped_samples += 1

    def _visibility_age(self, now):
        # The authoritative host counter was read first. Keep its conservative
        # start timestamp even when the owned-handle query completes late.
        last = self.latest
        age = now - (last["started_monotonic"] if last is not None else self.origin)
        if not _finite(age) or age < 0:
            return age, "invalid owned memory sample clock"
        self.max_visibility_age = max(self.max_visibility_age, age)
        if age <= STALE_SECONDS:
            return age, None
        if (last is not None
                and last["host"]["physical_available_bytes"] >= START_PHYSICAL_BYTES
                and last["host"]["commit_headroom_bytes"] >= START_COMMIT_BYTES
                and last["process"]["private_usage_bytes"] < SOFT_PRIVATE_BYTES
                and age <= SUSTAINED_LOSS_SECONDS):
            return age, None
        return age, "owned memory telemetry lost beyond freshness bound"

    def _fail(self, reason, now, **details):
        # Called with lock held. Retain the first failure and what each worker
        # was attempting, including one that never returns.
        if self.first_failure is None:
            self.first_failure = dict(reason=reason, monotonic=now,
                                      in_flight=dict(self.in_flight), **details)

    def _enter_query(self, record, phase):
        with self.lock:
            self.in_flight[record["worker"]] = dict(record, phase=phase)

    def sample(self, api, worker, scheduled):
        begin = _monotonic()
        record = {"recorded_utc": _utc(), "worker": worker, "scheduled_monotonic": scheduled,
                  "started_monotonic": begin, "elapsed_seconds": max(0.0, begin - self.origin),
                  "api_success": False, "accepted": False}
        try:
            self._enter_query(record, "host")
            record["host_started_monotonic"] = _monotonic()
            host = api.host()
            record["host_completed_monotonic"] = _monotonic()
            record["host"] = _check_host(host)

            self._enter_query(record, "process")
            record["process_started_monotonic"] = _monotonic()
            process = api.process(self.proc._handle)
            end = _monotonic()
            record["process_completed_monotonic"] = end
            record["process"] = _check_process(process)
            if not _finite(begin) or not _finite(end) or end < begin:
                raise ValueError("invalid monotonic sample timestamps")
            critical, soft = classify(record)
            record.update(api_success=True, completed_monotonic=end, duration_seconds=end - begin,
                          critical_reasons=critical, soft_reasons=soft)
        except Exception as error:
            end = _monotonic()
            record.update(completed_monotonic=end, error=repr(error)[:512])

        with self.lock:
            published = _monotonic()
            record["publication_monotonic"] = published
            if record["api_success"]:
                self._publish(record, published)
            else:
                self._fail("memory counter API failed or invalid", published,
                           worker=worker, error=record["error"])
            self.in_flight.pop(worker, None)
            if (published - begin > STALE_SECONDS or begin - scheduled >= POLL_SECONDS
                    or not record["api_success"]):
                self.last_delayed_samples[worker] = record
            self._append(record)

    def _publish(self, record, now):
        # Pressure remains authoritative even when a slow or out-of-order
        # result cannot refresh visibility.
        if record["soft_reasons"] and self.first_pressure is None:
            self.first_pressure = record
        if record["critical_reasons"] and self.first_critical is None:
            self.first_critical = record
        available = record["host"]["physical_available_bytes"]
        commit = record["host"]["commit_headroom_bytes"]
        private = record["process"]["private_usage_bytes"]
        self.min_physical = available if self.min_physical is None else min(self.min_physical, available)
        self.min_commit = commit if self.min_commit is None else min(self.min_commit, commit)
        self.max_private = private if self.max_private is None else max(self.max_private, private)

        age, loss = self._visibility_age(now)
        if loss is not None:
            # Check before accepting a replacement, even when supervision
            # missed the entire interval.
            self._fail(loss, now, sample_age_seconds=age)
        begin = record["started_monotonic"]
        if record["duration_seconds"] > STALE_SECONDS:
            self.delayed_samples += 1
        if self.first_failure is not None or not 0 <= now - begin <= STALE_SECONDS:
            return
        if self.latest is not None and begin <= self.latest["started_monotonic"]:
            return
        record["accepted"] = True
        self.latest = record
        if record["worker"] == "primary":
            self.latest_primary_start = begin
        else:
            self.standby_samples += 1
        if age > STALE_SECONDS:
            self.recovered_gaps += 1

    def status(self, now):
        with self.lock:
            if self.first_critical is not None:
                return {"severity": "critical", "reason": "critical memory pressure",
                        "counter_reasons": list(self.first_critical["critical_reasons"])}
            if self.first_pressure is not None:
                return {"severity": "soft", "reason": "memory pressure",
                        "counter_reasons": list(self.first_pressure["soft_reasons"])}
            if self.first_failure is None:
                if self.latest is not None and self.latest["publication_monotonic"] > now:
                    # The caller sampled the clock before this record was published.
                    now = _monotonic()
                age, loss = self._visibility_age(now)
                if loss is not None:
                    self._fail(loss, now, sample_age_seconds=age)
            if self.first_failure is not None:
                return {"severity": "soft", "reason": self.first_failure["reason"]}
            return None

    def _run(self, worker):
        try:
            api = _api_factory()
            standby = worker == "standby"
            scheduled = self.origin + (STANDBY_AFTER_SECONDS if standby else 0.0)
            while not self.stopping.wait(max(0.0, scheduled - _monotonic())):
                if standby:
                    with self.lock:
                        due = self.latest_primary_start + STANDBY_AFTER_SECONDS
                    if _monotonic() < due:
                        scheduled = due
                        continue
                begin = _monotonic()
                self.sample(api, worker, scheduled)
                # An overrun makes the next poll due as soon as this worker
                # becomes free. Attribute the gap to that attempt alone.
                scheduled = max(begin + POLL_SECONDS, _monotonic())
            self._collect_final_peaks(api)
        except BaseException as error:
            with self.lock:
                self._fail("memory sampler failed", _monotonic(),
                           worker=worker, error=repr(error)[:512])

    def _collect_final_peaks(self, api):
        with self.lock:
            if not self.confirmed_exit or self.final_query_claimed:
                return
            self.final_query_claimed = True
        try:
            counters = _check_process(api.process(self.proc._handle))
            final = {"available": True, "queried_after_confirmed_exit": True,
                     "recorded_utc": _utc(), "monotonic": _monotonic(),
                     "kernel_peak_working_set_bytes": counters["kernel_peak_working_set_bytes"],
                     "kernel_peak_pagefile_usage_bytes": counters["kernel_peak_pagefile_usage_bytes"],
                     "private_usage_peak_not_provided_by_this_api": True}
        except Exception as error:
            final = {"available": False, "queried_after_confirmed_exit": True,
                     "reason": "retained-handle final query failed", "error": repr(error)[:512]}
        with self.lock:
            self.final_peaks = final

    def stop_and_report(self, confirmed_exit):
        with self.lock:
            self.confirmed_exit = bool(confirmed_exit)
        self.stopping.set()
        join_deadline = _monotonic() + JOIN_SECONDS
        for thread in self.workers.values():
            if thread.ident is not None:
                thread.join(timeout=max(0.0, join_deadline - _monotonic()))
        workers = {worker: {"started": thread.ident is not None, "joined": not thread.is_alive()}
                   for worker, thread in self.workers.items()}
        joined = all(state["joined"] for state in workers.values())
        with self.lock:
            # Deep-copy/seal while locked: late daemon completion cannot mutate
            # returned telemetry or a stop classification during JSON encoding.
            report = copy.deepcopy({
                "schema": "enpro-owned-memory-telemetry-v1", "poll_target_seconds": POLL_SECONDS,
                "stale_after_seconds": STALE_SECONDS, "sample_limit": MAX_SAMPLES,
                "sustained_loss_after_seconds": SUSTAINED_LOSS_SECONDS,
                "max_owned_visibility_age_seconds": self.max_visibility_age,
                "fresh_recoveries_past_500ms": self.recovered_gaps,
                "delayed_query_count": self.delayed_samples,
                "standby_after_seconds": STANDBY_AFTER_SECONDS,
                "standby_accepted_samples": self.standby_samples,
                "sampler_workers": workers, "last_delayed_samples": self.last_delayed_samples,
                "in_flight_at_report": self.in_flight,
                "sampler_started": workers["primary"]["started"], "sampler_joined": joined,
                "sampler_cleanup_uncertain": not joined, "confirmed_process_exit": bool(confirmed_exit),
                "sample_attempts": self.sample_attempts, "dropped_samples": self.dropped_samples,
                "samples": self.samples, "first_sampling_failure": self.first_failure,
                "first_pressure_sample": self.first_pressure, "first_critical_sample": self.first_critical,
                "sampled_max_private_usage_bytes": self.max_private,
                "sampled_min_available_physical_bytes": self.min_physical,
                "sampled_min_commit_headroom_bytes": self.min_commit,
                "post_exit_kernel_peaks": self.final_peaks,
                "limits_are_polling_guards_not_allocation_fences": True,
                "sampled_private_max_is_not_true_kernel_peak": True})
        if not joined:
            report["post_exit_kernel_peaks"] = {"available": False,
                "reason": "sampler blocked or final query unfinished at bounded join; final interval unknown"}
        elif not confirmed_exit:
            report["post_exit_kernel_peaks"] = {"available": False,
                "reason": "process exit not confirmed; no post-exit query authorized"}
        return report
