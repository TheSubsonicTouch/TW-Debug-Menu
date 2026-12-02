"""mission_skip.py - LocalServer side of the Triad Wars Mission Skip pack.

Thin shim: handlers.py (which cannot import from the MissionSkip folder
directly) loads this module instead; everything lives in
../MissionSkip/mission_skip.py. Shipped by the MissionSkip installer; do not
hand-edit. If the MissionSkip folder is missing the shim degrades to a
no-op so the game is never broken by the hook.
"""
import os

_HERE = os.path.dirname(os.path.abspath(__file__))
_CORE = os.path.join(_HERE, os.pardir, "MissionSkip", "mission_skip.py")


def _load():
    if not os.path.exists(_CORE):
        return None
    import importlib.util
    spec = importlib.util.spec_from_file_location("tw_mission_skip_core", _CORE)
    mod = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(mod)
    except Exception:
        return None
    return mod


def available():
    return _load() is not None


def apply_pending_flag(state_obj=None, state_path=None):
    """Consume LocalServer/mission_skip.request if present.

    Rewrites the stored game blobs with the mission-skip rules, persists the
    target set in the profile (state.json -> "MissionSkip", not a client data
    bag), saves the profile and moves the flag to mission_skip.request.done
    (or .failed with the error). Never raises when wrapped in try/except.
    """
    core = _load()
    if core is None:
        return False
    return core.apply_pending_flag(state_obj, state_path)


def apply_to_blob(value, data=None, mode="all", field=None):
    """Re-apply the persisted skip to one blob the client POSTed to be saved."""
    core = _load()
    if core is None:
        return value
    try:
        return core.apply_to_blob(value, data, mode, field)
    except Exception:
        return value
