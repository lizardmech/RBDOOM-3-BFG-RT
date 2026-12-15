"""One explicitly invoked, visible, owned child; importing this file does nothing.

UserRun is responsible for authorization, physical isolation, fresh console paths,
input hashes, and refusing existing game processes.  This helper never discovers
processes by name, launches a second child, or controls gameplay/focus.  A return
with exit_uncertain=True prohibits an after snapshot or another attempt.
"""

from contextlib import ExitStack
import datetime
import os
from pathlib import Path
import signal
import subprocess
import threading
import time

import MemoryGuard
import WatchdogObservation as O


HARD_SECONDS = 240.0
LATEST_CLOSE_SECONDS = 230.0
GRACE_SECONDS = 10.0
OBSERVE_SECONDS = 26.0
POLL_SECONDS = 0.25
CONFIRM_SECONDS = 5.0
READ_BYTES = 64 * 1024
LINE_BYTES = 16 * 1024
FAILURE_MARKER = "Clean static renderer unavailable:"
ABI_FAILURE_MARKER = "Native tone mapping shader ABI rejected:"
VULKAN_ERROR_MARKER = "[Vulkan] ERROR"
SUBMISSION_MARKER = "Core preview first GPU scene submitted:"

# Small injection seams for fake-only tests; none performs work on import.
_monotonic = time.monotonic
_sleep = time.sleep
_popen = subprocess.Popen
_memory_preflight = MemoryGuard.preflight
_memory_monitor = MemoryGuard.Monitor


def _utc_now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def _startup_info():
    if os.name != "nt":
        raise RuntimeError("Owned admission requires interactive Windows")
    # No STARTF_USESHOWWINDOW, SW_HIDE, detached, or no-window flags.
    return subprocess.STARTUPINFO()


class _OwnedInterruptGuard:
    """Capture Ctrl+C throughout creation, supervision, and owned cleanup.

    Windows CreateProcess can succeed before Popen.__init__ returns. Allowing
    the normal SIGINT handler to raise inside that interval would lose our
    reference to the successful child. Raising during poll, final cleanup, or
    between termination bookkeeping and its actual call is unsafe too. The
    watchdog services this flag even if the foreground callback is blocked.
    The child's visible startup flags stay unchanged.
    """

    def __init__(self, owner):
        self.owner = owner
        self.installed = False

    def _capture(self, signum, frame):
        # No locks, IO, process APIs, or window APIs in the signal handler.
        self.owner.note_interrupt()
        if self.owner.creating:
            self.owner.result["creation_interrupt_deferred"] = True

    def __enter__(self):
        self.previous = signal.getsignal(signal.SIGINT)
        signal.signal(signal.SIGINT, self._capture)
        self.installed = True
        return self

    def restore(self):
        if self.installed:
            signal.signal(signal.SIGINT, self.previous)
            self.installed = False


class _WindowsAPI:
    """Loaded only when an explicitly invoked run needs normal close."""

    def __init__(self):
        import ctypes
        from ctypes import wintypes

        self.ctypes = ctypes
        self.wintypes = wintypes
        self.user32 = ctypes.WinDLL("user32", use_last_error=True)
        self.callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND,
                                               wintypes.LPARAM)
        self.user32.EnumWindows.argtypes = [self.callback_type, wintypes.LPARAM]
        self.user32.EnumWindows.restype = wintypes.BOOL
        self.user32.IsWindow.argtypes = [wintypes.HWND]
        self.user32.IsWindow.restype = wintypes.BOOL
        self.user32.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]
        self.user32.GetAncestor.restype = wintypes.HWND
        self.user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR,
                                             ctypes.c_int]
        self.user32.GetClassNameW.restype = ctypes.c_int
        self.user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND,
                                                        ctypes.POINTER(wintypes.DWORD)]
        self.user32.GetWindowThreadProcessId.restype = wintypes.DWORD
        self.user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT,
                                           wintypes.WPARAM, wintypes.LPARAM]
        self.user32.PostMessageW.restype = wintypes.BOOL

    def windows(self):
        found = []

        @self.callback_type
        def collect(hwnd, _):
            found.append(hwnd)
            return True

        if not self.user32.EnumWindows(collect, 0):
            raise self.ctypes.WinError(self.ctypes.get_last_error())
        return found

    def is_window(self, hwnd):
        return bool(self.user32.IsWindow(hwnd))

    def is_top_level(self, hwnd):
        return self.user32.GetAncestor(hwnd, 2) == hwnd  # GA_ROOT

    def class_name(self, hwnd):
        buffer = self.ctypes.create_unicode_buffer(256)
        if not self.user32.GetClassNameW(hwnd, buffer, len(buffer)):
            return ""
        return buffer.value

    def pid(self, hwnd):
        pid = self.wintypes.DWORD()
        self.user32.GetWindowThreadProcessId(hwnd, self.ctypes.byref(pid))
        return pid.value

    def post_close(self, hwnd):
        posted = bool(self.user32.PostMessageW(hwnd, 0x0010, 0, 0))  # WM_CLOSE
        return posted, None if posted else self.ctypes.get_last_error()


_window_api = _WindowsAPI


def _close_owned_window(proc):
    """One post, only to a unique D3BFG top-level window of the live child."""
    outcome = {"posted": False, "reason": None, "matched_windows": 0}
    if proc.poll() is not None:
        outcome["reason"] = "owned child already exited"
        return outcome
    api = _window_api()

    def matches(hwnd):
        return (api.is_window(hwnd) and api.is_top_level(hwnd)
                and api.class_name(hwnd) == "D3BFG" and api.pid(hwnd) == proc.pid)

    matches_now = [hwnd for hwnd in api.windows() if matches(hwnd)]
    outcome["matched_windows"] = len(matches_now)
    if len(matches_now) != 1:
        outcome["reason"] = "owned D3BFG window is not unique"
        return outcome
    hwnd = matches_now[0]
    outcome["hwnd"] = int(hwnd)
    # EnumWindows membership alone is insufficient. Revalidate the HWND, class,
    # top-level relationship, retained child's liveness, and PID immediately
    # before the sole nonblocking post. No window title is ever read.
    if not matches(hwnd) or proc.poll() is not None or api.pid(hwnd) != proc.pid:
        outcome["reason"] = "owned window failed revalidation"
        return outcome
    outcome["posted"], error = api.post_close(hwnd)
    outcome["reason"] = "WM_CLOSE posted" if outcome["posted"] else "PostMessageW failed"
    if error is not None:
        outcome["win32_error"] = error
    return outcome


class _ConsoleTail:
    """Incremental reads of explicit files only; memory and per-tick IO bounded."""

    def __init__(self, paths, startup_owner=None):
        if isinstance(paths, (str, bytes, os.PathLike)):
            raise TypeError("console_paths must be an explicit sequence of paths")
        self.paths = tuple(Path(p) for p in paths)
        if not self.paths or len(self.paths) > 8 or len(set(self.paths)) != len(self.paths):
            raise ValueError("supply one to eight distinct current-run console paths")
        self.streams = {}
        self.pending = {p: b"" for p in self.paths}
        self.skipping = {p: False for p in self.paths}
        self.bytes_read = 0
        self.read_calls = 0
        self.startup_owner = startup_owner

    @staticmethod
    def _marker(line):
        text = line.decode("utf-8", errors="replace").strip(" \t\r\x00")
        # Exact leading diagnostics, including the native fatal prefix. Echoes do not count.
        diagnostic = text.removeprefix("FATAL ERROR: ")
        if (diagnostic.startswith(FAILURE_MARKER) or diagnostic.startswith(ABI_FAILURE_MARKER)
                or diagnostic.startswith(VULKAN_ERROR_MARKER)):
            return "failure", text
        if text.startswith(SUBMISSION_MARKER):
            return "submission", text
        return None

    def read_markers(self):
        found = []
        for source_index, path in enumerate(self.paths):
            stream = self.streams.get(path)
            if stream is None:
                try:
                    stream = path.open("rb")
                except FileNotFoundError:
                    continue
                self.streams[path] = stream
            chunk = stream.read(READ_BYTES)
            self.read_calls += 1
            self.bytes_read += len(chunk)
            if not chunk:
                continue
            pieces = chunk.split(b"\n")
            for index, piece in enumerate(pieces):
                complete = index < len(pieces) - 1
                if not self.skipping[path]:
                    combined = self.pending[path] + piece
                    line = combined[:LINE_BYTES]
                    marker = self._marker(line)
                    if marker:
                        found.append({"kind": marker[0], "line": marker[1],
                                      "path": str(path), "partial": not complete,
                                      "truncated": len(combined) > LINE_BYTES})
                    if complete and len(combined) <= LINE_BYTES:
                        try:
                            O.note_startup(self.startup_owner, line, source_index)
                        except BaseException:
                            pass
                    self.pending[path] = b"" if complete else line
                    if not complete and len(combined) > LINE_BYTES:
                        self.skipping[path] = True
                if complete:
                    self.pending[path] = b""
                    self.skipping[path] = False
        return found

    def close(self):
        for stream in self.streams.values():
            stream.close()


class _OwnedRun:
    def __init__(self):
        self.lock = threading.RLock()
        self._startup_observation = None
        self.proc = None
        self.start = None
        self.hard_deadline = None
        self.latest_close = None
        self.observation_deadline = None
        self.grace_deadline = None
        self.termination_at = None
        self.close_dispatch = None
        self.memory = None
        self.memory_close_requested = False
        self.interrupt_requested = False
        self.helper_failure_requested = False
        self.creating = False
        self.result = {
            "executed": False, "pid": None, "watchdog_seconds": HARD_SECONDS,
            "watchdog_established_before_creation": False,
            "watchdog_thread_joined": False, "watchdog_triggered": False,
            "normal_close_attempted": False, "normal_close_attempt": None,
            "termination_calls": 0, "termination_reason": None,
            "first_failure": None, "first_gpu_submission": None,
            "first_required_failure_observed": False,
            "first_GPU_submission_observed": False,
            "creation_interrupt_deferred": False,
            "interrupted": False, "interrupt_requests": 0,
            "close_reason": None, "returncode": None, "exit_kind": "not_created",
            "exit_uncertain": False, "errors": [],
        }

    def error(self, context, error):
        with self.lock:
            self.result["errors"].append({"context": context, "error": repr(error),
                                           "elapsed_seconds": self.elapsed()})

    def elapsed(self):
        return max(0.0, _monotonic() - self.start) if self.start is not None else 0.0

    def note_interrupt(self):
        # This also runs from the wrapper's SIGINT handler: deliberately no lock.
        self.interrupt_requested = True
        self.result["interrupted"] = True
        self.result["interrupt_requests"] += 1

    def arm(self):
        self.start = _monotonic()
        self.hard_deadline = self.start + HARD_SECONDS
        self.latest_close = self.start + LATEST_CLOSE_SECONDS
        self.result.update(creation_start_monotonic=self.start,
                           absolute_termination_deadline_monotonic=self.hard_deadline,
                           latest_normal_close_monotonic=self.latest_close)

    def publish(self, proc):
        # Keep this exact Popen object alive until cleanup and watchdog join end.
        with self.lock:
            self.proc = proc
            self.result.update(executed=True, pid=proc.pid, created_utc=_utc_now(),
                               creation_elapsed_seconds=self.elapsed())
        # This exact retained Popen/handle, never a PID lookup, owns all queries.
        try:
            self.memory = _memory_monitor(proc, self.start)
            if self.memory is not None:
                self.memory.start()
        except BaseException as error:
            with self.lock:
                self.result.setdefault("first_memory_stop", {
                    "severity": "soft", "reason": "memory sampler setup failed",
                    "error": repr(error)[:512], "elapsed_seconds": self.elapsed()})
                self.memory_close_requested = True
            self.request_close("memory guard: memory sampler setup failed",
                               grace_seconds=MemoryGuard.PRESSURE_GRACE_SECONDS)
            raise

    def exited(self):
        proc = self.proc
        if proc is None:
            return False
        try:
            code = proc.poll()
        except BaseException as error:
            self.error("owned-handle poll", error)
            self.helper_failure_requested = True
            if isinstance(error, KeyboardInterrupt):
                self.note_interrupt()
            return False
        if code is None:
            return False
        with self.lock:
            self.result["returncode"] = code
            self.result["exit_uncertain"] = False
            if self.result["termination_calls"]:
                kind = "forced_terminated"
            else:
                kind = "process_exited"
            self.result["exit_kind"] = kind
            self.result.setdefault("exit_observed_elapsed_seconds", self.elapsed())
        return True

    def request_close(self, reason, grace_seconds=GRACE_SECONDS):
        if self.proc is None or self.exited():
            return
        now = _monotonic()
        with self.lock:
            if self.result["normal_close_attempted"]:
                if grace_seconds < GRACE_SECONDS:
                    self.grace_deadline = min(self.grace_deadline,
                                              now + grace_seconds, self.hard_deadline)
                    self.result["normal_close_attempt"]["effective_grace_deadline_monotonic"] = self.grace_deadline
                return
            self.result["normal_close_attempted"] = True
            self.result["close_reason"] = reason
            self.grace_deadline = min(now + grace_seconds, self.hard_deadline)
            attempt = {"reason": reason, "elapsed_seconds": now - self.start,
                       "grace_deadline_monotonic": self.grace_deadline, "result": {}}
            self.result["normal_close_attempt"] = attempt
        # Queue only. Neither foreground supervision nor the hard watchdog ever
        # enters the potentially blocking window helper.
        if self.close_dispatch is not None:
            self.close_dispatch()
        else:
            self.error("normal close", RuntimeError("normal-close worker unavailable"))

    def perform_close(self):
        with self.lock:
            attempt = self.result["normal_close_attempt"]
            if attempt is None or "helper_started_elapsed_seconds" in attempt:
                return
            attempt["helper_started_elapsed_seconds"] = self.elapsed()
        try:
            outcome = _close_owned_window(self.proc)
        except BaseException as error:
            self.error("normal close", error)
            outcome = {"posted": False, "reason": "normal-close helper failed",
                       "error": repr(error)}
        with self.lock:
            attempt["result"] = outcome

    def terminate(self, reason, from_watchdog=False):
        if self.proc is None or self.exited():
            return
        with self.lock:
            if self.result["termination_calls"]:
                return
            self.termination_at = _monotonic()
            self.result.update(termination_calls=1, termination_reason=reason,
                               terminated_pid=self.proc.pid,
                               termination_elapsed_seconds=self.termination_at - self.start)
            if from_watchdog:
                self.result["watchdog_triggered"] = True
        try:
            # Popen.terminate uses the retained process handle on Windows.
            self.proc.terminate()
        except BaseException as error:
            self.error("owned-handle terminate", error)
            self.result["termination_error"] = repr(error)

    def observe(self, markers):
        failure_seen = False
        for marker in markers:
            with self.lock:
                key = "first_failure" if marker["kind"] == "failure" else "first_gpu_submission"
                if self.result[key] is None:
                    receipt = _monotonic()
                    self.result[key] = dict(marker, received_monotonic=receipt,
                                            received_elapsed_seconds=receipt - self.start)
                    self.result["first_required_failure_observed" if marker["kind"] == "failure"
                                else "first_GPU_submission_observed"] = True
                    if marker["kind"] == "submission":
                        self.observation_deadline = receipt + OBSERVE_SECONDS
                        self.result["submission_observation_deadline_monotonic"] = self.observation_deadline
                if marker["kind"] == "failure":
                    failure_seen = True
        if failure_seen:
            self.request_close("first structured renderer failure")
            # A real failure remains the outcome even if shutdown was already
            # requested after a submission. Do not post again or extend grace.
            with self.lock:
                if not self.memory_close_requested:
                    self.result["close_reason"] = "first structured renderer failure"

    def service_memory(self, now, from_watchdog=False):
        if self.memory is None:
            return
        try:
            status = self.memory.status(now)
        except BaseException as error:
            status = {"severity": "soft", "reason": "memory status helper failed",
                      "error": repr(error)[:512]}
        if status is None:
            return
        with self.lock:
            self.result.setdefault("first_memory_stop", dict(status,
                                   elapsed_seconds=now - self.start))
            if status["severity"] == "soft":
                self.memory_close_requested = True
        if status["severity"] == "critical":
            with self.lock:
                self.result.setdefault("critical_memory_stop", dict(status,
                                       elapsed_seconds=now - self.start))
            self.terminate("critical memory pressure", from_watchdog)
            return
        # request_close shortens an already-running ordinary grace before
        # dispatch. It never posts twice or extends the absolute deadline.
        self.request_close("memory guard: " + status["reason"],
                           grace_seconds=MemoryGuard.PRESSURE_GRACE_SECONDS)
        with self.lock:
            self.result["memory_pressure_termination_deadline_monotonic"] = self.grace_deadline
            self.result["close_reason"] = "memory guard: " + self.result["first_memory_stop"]["reason"]

    def service_deadlines(self, from_watchdog=False):
        if self.proc is None or self.exited() or self.hard_deadline is None:
            return
        now = _monotonic()
        if now >= self.hard_deadline:
            self.terminate("absolute owned-process deadline", from_watchdog)
            return
        self.service_memory(now, from_watchdog)
        if self.result["termination_calls"]:
            return
        if self.grace_deadline is not None and now >= self.grace_deadline:
            reason = "normal-close grace expired"
            with self.lock:
                if self.memory_close_requested:
                    reason = "memory guard grace expired: " + self.result["first_memory_stop"]["reason"]
            self.terminate(reason, from_watchdog)
        elif self.interrupt_requested:
            self.request_close("keyboard interrupt")
        elif self.helper_failure_requested:
            self.request_close("supervision helper failure")
        elif now >= self.latest_close:
            self.request_close("latest normal-close deadline")
        elif (self.observation_deadline is not None and now >= self.observation_deadline
              and self.result["first_failure"] is None):
            self.request_close("first GPU submission observation complete")

    def wait_seconds(self):
        """Never intentionally sleep past an upcoming close/termination bound."""
        now = _monotonic()
        deadlines = [self.hard_deadline]
        if self.grace_deadline is not None:
            deadlines.append(self.grace_deadline)
        elif not self.result["normal_close_attempted"]:
            deadlines.extend([self.latest_close, self.observation_deadline])
        if self.termination_at is not None:
            deadlines.append(self.termination_at + CONFIRM_SECONDS)
        future = [deadline - now for deadline in deadlines
                  if deadline is not None and deadline > now]
        cadence = min(POLL_SECONDS, MemoryGuard.POLL_SECONDS) if self.memory is not None else POLL_SECONDS
        return min([cadence] + future)


class _DeadlineWatchdog:
    def __init__(self, owner):
        self.owner = owner
        self.ready = threading.Event()
        self.armed = threading.Event()
        self.stopping = threading.Event()
        self.close_ready = threading.Event()
        self.close_requested = threading.Event()
        self.thread = threading.Thread(target=self._run, name="OwnedAdmissionDeadline",
                                       daemon=False)
        # A stuck UI helper cannot hold the hard timer or interpreter alive.
        # Its bounded join is reported separately from confirmed child exit.
        self.close_thread = threading.Thread(target=self._run_close,
                                             name="OwnedAdmissionNormalClose", daemon=True)
        self.started = False
        self.close_started = False
        self.owner.close_dispatch = self.close_requested.set

    def start(self):
        self.thread.start()
        self.started = True
        self.close_thread.start()
        self.close_started = True
        if not self.ready.wait(timeout=2) or not self.close_ready.wait(timeout=2):
            raise RuntimeError("watchdog did not become ready; process not created")

    def arm(self):
        self.armed.set()
        if not self.thread.is_alive() or not self.close_thread.is_alive():
            raise RuntimeError("watchdog unavailable; process not created")

    def _run(self):
        self.ready.set()
        self.armed.wait()
        while not self.stopping.is_set():
            try:
                self.owner.service_deadlines(from_watchdog=True)
            except BaseException as error:
                self.owner.error("watchdog", error)
                self.owner.request_close("watchdog helper failure")
            self.stopping.wait(self.owner.wait_seconds())

    def _run_close(self):
        self.close_ready.set()
        self.close_requested.wait()
        if not self.stopping.is_set():
            self.owner.perform_close()

    def stop_and_join(self):
        self.stopping.set()
        self.armed.set()  # Also releases an unarmed thread after creation failure.
        self.close_requested.set()
        if self.started:
            self.thread.join(timeout=2)
        if self.close_started:
            self.close_thread.join(timeout=POLL_SECONDS)
        self.owner.result["normal_close_worker_joined"] = not self.close_thread.is_alive()
        if self.close_thread.is_alive():
            self.owner.error("normal-close worker join", RuntimeError("close helper still blocked"))
        return not self.thread.is_alive()


def _await_exit(owner, cleanup_reason=None):
    """Normal grace plus one termination, then bounded exit confirmation."""
    while True:
        try:
            if owner.exited():
                return
            if cleanup_reason is not None:
                owner.request_close(cleanup_reason)
            owner.service_deadlines()
            if owner.exited():
                return
        except BaseException as error:
            owner.error("cleanup supervision", error)
            owner.helper_failure_requested = True
            if isinstance(error, KeyboardInterrupt):
                owner.note_interrupt()
        if (owner.termination_at is not None
                and _monotonic() >= owner.termination_at + CONFIRM_SECONDS):
            owner.result.update(exit_uncertain=True, exit_kind="exit_uncertain")
            return
        try:
            _sleep(owner.wait_seconds())
        except BaseException as error:
            # Repeated Ctrl+C must not bypass cleanup of the retained child.
            owner.error("cleanup wait", error)


def run_owned(arguments, cwd, stdout_path, stderr_path, console_paths, on_created=None, *, env=None):
    """Run exactly one child only when explicitly called by the future UserRun.

    Returns JSON-compatible diagnostics, including failures. A callback failure or
    Ctrl+C requests the same single normal close, then bounded owned-handle
    cleanup. No retry, process search, synthetic input, or focus action occurs.
    """
    owner = _OwnedRun()
    watch = None
    tails = None
    files = ExitStack()
    creation_attempted = False
    interrupts = _OwnedInterruptGuard(owner)
    try:
        interrupts.__enter__()
        tails = _ConsoleTail(console_paths, startup_owner=owner)
        if not isinstance(arguments, (list, tuple)) or not arguments:
            raise ValueError("arguments must be a nonempty explicit argv sequence")
        startupinfo = _startup_info()
        watch = _DeadlineWatchdog(owner)
        watch.start()
        stdout = files.enter_context(open(stdout_path, "xb"))
        stderr = files.enter_context(open(stderr_path, "xb"))
        # Authoritative fresh host gate after setup and UserRun's locked
        # authorization/input checks, immediately before arming/sole creation.
        try:
            owner.result["memory_preflight"] = _memory_preflight()
        except MemoryGuard.MemoryPreflightError as error:
            owner.result["memory_preflight"] = error.receipt
            raise
        # The capture-only SIGINT handler also covers the host API query.
        # A precreation interrupt cancels this attempt without creating a child.
        if owner.interrupt_requested:
            raise KeyboardInterrupt("Interrupted before owned process creation")
        owner.arm()  # Absolute monotonic origin is before process creation.
        watch.arm()  # The independent watchdog is active before the only Popen.
        owner.result["watchdog_established_before_creation"] = True
        owner.creating = True
        try:
            creation_attempted = True
            proc = _popen(arguments, cwd=cwd, stdin=subprocess.DEVNULL,
                          stdout=stdout, stderr=stderr, startupinfo=startupinfo, env=env,
                          creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0x200))
            owner.publish(proc)
        finally:
            owner.creating = False
        # Enforce an already elapsed deadline before user callback or log work.
        owner.service_deadlines()
        if on_created is not None:
            on_created(dict(owner.result))
        while True:
            owner.observe(tails.read_markers())
            owner.service_deadlines()
            if owner.exited():
                break
            if owner.termination_at is not None:
                _await_exit(owner)
                break
            _sleep(owner.wait_seconds())
    except BaseException as error:
        owner.result["wrapper_error"] = repr(error)
        owner.error("wrapper", error)
        if isinstance(error, KeyboardInterrupt):
            owner.note_interrupt()
        if owner.proc is None:
            owner.result["exit_kind"] = "creation_failed" if creation_attempted else "preparation_failed"
            if creation_attempted:
                # Even OSError may follow successful Windows CreateProcess but
                # precede Popen returning its handle (pipe/thread-handle close).
                # No retained handle means nonexecution cannot be confirmed.
                owner.result.update(exit_uncertain=True, exit_kind="creation_uncertain")
        else:
            try:
                owner.request_close("keyboard interrupt" if isinstance(error, KeyboardInterrupt)
                                    else "wrapper failure")
            except BaseException as cleanup_error:
                owner.error("initial failure cleanup", cleanup_error)
                owner.helper_failure_requested = True
                if isinstance(cleanup_error, KeyboardInterrupt):
                    owner.note_interrupt()
    finally:
        if owner.proc is not None:
            _await_exit(owner, cleanup_reason="wrapper final cleanup")
        if watch is not None:
            try:
                owner.result["watchdog_thread_joined"] = watch.stop_and_join()
            except BaseException as error:
                owner.error("watchdog join", error)
                owner.result["watchdog_thread_joined"] = False
            if not owner.result["watchdog_thread_joined"]:
                owner.result["exit_uncertain"] = True
                owner.error("watchdog join", RuntimeError("watchdog cleanup not confirmed"))
        if owner.memory is not None:
            try:
                owner.result["memory_guard"] = owner.memory.stop_and_report(
                    not owner.result["exit_uncertain"] and type(owner.result["returncode"]) is int)
                # Stop reasons are copied separately; telemetry late completion
                # cannot change which pressure deadline controlled this child.
                owner.result["memory_guard"]["first_stop"] = owner.result.get("first_memory_stop")
                owner.result["memory_guard"]["critical_stop"] = owner.result.get("critical_memory_stop")
            except BaseException as error:
                owner.error("memory sampler cleanup", error)
                owner.result["memory_guard"] = {
                    "schema": "enpro-owned-memory-telemetry-v1",
                    "sampler_cleanup_uncertain": True, "error": repr(error)[:512]}
        if tails is not None:
            owner.result.update(console_bytes_read=tails.bytes_read,
                                console_read_calls=tails.read_calls)
            try:
                tails.close()
            except BaseException as error:
                owner.error("console close", error)
        try:
            files.close()
        except BaseException as error:
            owner.error("stdio close", error)
        try:
            interrupts.restore()
        except BaseException as error:
            owner.error("SIGINT handler restore", error)
        owner.result.update(elapsed_seconds_from_creation_start=owner.elapsed(),
                            finished_utc=_utc_now())
    return owner.result
