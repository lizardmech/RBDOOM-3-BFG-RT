"""Bounded, best-effort value receipts. No file IO, native queries or locks."""
import math
import time

_monotonic = time.monotonic
_EXACT_STARTUP = {
    b"----- Initializing Decls -----": "decls_initializing",
    b"------- Input Initialization -------": "input_initializing",
    b"----- Initializing Render Shaders -----": "shaders_initializing",
    b"----- Initializing Sound System ------": "sound_initializing",
    b"------- Initializing renderSystem --------": "renderer_initializing",
    b"--------- Initializing Game ----------": "game_initializing",
    b"Preloading images...": "images_preloading",
    b"--- Common Initialization Complete ---": "common_initialization_complete",
}

def make_sample():
    return dict(query_step="not_queried", window_present=None,
                pid_lookup_succeeded=None, pid_nonzero=None,
                query_valid=None, ownership="not_sampled", finalized=False)

def note(sample, **values):
    try:
        if sample is not None:
            sample.update(values)
    except BaseException:
        pass

def _time():
    try:
        value = _monotonic()
        return value if type(value) in (int, float) and math.isfinite(value) and value >= 0 else None
    except BaseException:
        return None

def note_startup(owner, line, source_index):
    """Only completed, untruncated lines reach here; retain a label, not content."""
    try:
        if owner is None:
            return
        text = line.strip(b" \t\r\x00")
        label = _EXACT_STARTUP.get(text)
        if text.startswith(b"Created Vulkan device:"):
            label = "vulkan_device_created"
        elif text.startswith(b"QA Timing IIS: "):
            value = text[len(b"QA Timing IIS: "):]
            if value.endswith(b"ms") and 0 < len(value[:-2]) <= 10 and value[:-2].isdigit():
                label = "common_qa_timing"
        if label is not None:
            # One immutable value assignment. Both threads can read the receipt;
            # no queue, unbounded history, resource pin or additional lock.
            owner._startup_observation = (label, _time(), source_index)
    except BaseException:
        pass

def finish(sample, owner, owned=None):
    """Called once with the original query's values, before its policy branch."""
    try:
        if sample is None or sample.get("finalized"):
            return
        startup = getattr(owner, "_startup_observation", None)
        receipt = _time()
        if sample["ownership"] not in ("query_error", "unavailable", "not_sampled"):
            sample["ownership"] = "owned" if owned else "nonowned"
        correlated = None
        if (startup is not None and receipt is not None
                and startup[1] is not None and startup[1] <= receipt):
            correlated = dict(marker=startup[0], observed_monotonic=startup[1],
                              source_index=startup[2])
        sample.update(sample_monotonic=receipt, time_valid=receipt is not None,
                      sample_time_kind=("pre_foreground_guard_failure_receipt"
                                        if sample["ownership"] == "not_sampled"
                                        else "after_query_before_policy_receipt"),
                      latest_known_startup=correlated,
                      marker_is_reader_observation_not_engine_emission=True,
                      native_identifiers_redacted=True, finalized=True)
    except BaseException:
        pass

def tag_error(error, sample):
    try:
        if sample is not None:
            error._watchdog_sample = sample
    except BaseException:
        pass

def attach_stop(stop, error):
    """After the original close request. Never queries, serializes or writes IO."""
    try:
        sample = getattr(error, "_watchdog_sample", None)
        if sample is not None:
            stop["observation"] = dict(sample)
    except BaseException:
        pass
