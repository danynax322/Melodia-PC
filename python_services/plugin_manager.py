import os
import importlib.util
import threading
from typing import Any, Callable, Dict, List


class PluginAPI:
    def __init__(self, plugin_name: str, logger_cb: Callable[[str], None]):
        self.plugin_name = plugin_name
        self._log = logger_cb
        self._track_hooks: List[Callable[[Dict[str, Any]], None]] = []
        self._pause_hooks: List[Callable[[bool], None]] = []

    def log(self, message: str) -> None:
        if self._log:
            self._log(f"[Plugin:{self.plugin_name}] {message}")

    def on_track_started(self, fn: Callable[[Dict[str, Any]], None]) -> Callable[[Dict[str, Any]], None]:
        self._track_hooks.append(fn)
        return fn

    def on_playback_paused(self, fn: Callable[[bool], None]) -> Callable[[bool], None]:
        self._pause_hooks.append(fn)
        return fn


class PluginManager:
    def __init__(self, logger_cb: Callable[[str], None], plugins_dir: str = "plugins"):
        self._log = logger_cb
        self.plugins_dir = plugins_dir
        self._apis: List[PluginAPI] = []
        self._loaded_names: List[str] = []
        self._lock = threading.Lock()
        self.reload_plugins()

    def reload_plugins(self) -> List[str]:
        os.makedirs(self.plugins_dir, exist_ok=True)
        loaded_apis: List[PluginAPI] = []
        loaded_names: List[str] = []

        for fname in sorted(os.listdir(self.plugins_dir)):
            if not fname.endswith(".py") or fname.startswith("_"):
                continue
            mod_name = os.path.splitext(fname)[0]
            full_path = os.path.join(self.plugins_dir, fname)
            try:
                spec = importlib.util.spec_from_file_location(f"melodia_plugin_{mod_name}", full_path)
                if spec is None or spec.loader is None:
                    continue
                module = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(module)

                api = PluginAPI(mod_name, self._log)
                entry_fn = getattr(module, "setup", None) or getattr(module, "register_plugin", None)
                if callable(entry_fn):
                    entry_fn(api)
                loaded_apis.append(api)
                loaded_names.append(mod_name)
                if self._log:
                    self._log(f"[Plugins] Загружен плагин: {mod_name}")
            except Exception as e:
                if self._log:
                    self._log(f"[Plugins] Ошибка загрузки '{fname}': {e}")

        with self._lock:
            self._apis = loaded_apis
            self._loaded_names = loaded_names
        return list(loaded_names)

    def get_loaded_plugins(self) -> List[str]:
        with self._lock:
            return list(self._loaded_names)

    def dispatch_track_started(self, track_info: Dict[str, Any]) -> None:
        with self._lock:
            apis_snapshot = list(self._apis)
        if not apis_snapshot:
            return

        def _worker():
            for api in apis_snapshot:
                for hook in api._track_hooks:
                    try:
                        hook(dict(track_info))
                    except Exception as e:
                        api.log(f"Ошибка в обработчике on_track_started: {e}")

        threading.Thread(target=_worker, daemon=True).start()

    def dispatch_playback_paused(self, is_paused: bool) -> None:
        with self._lock:
            apis_snapshot = list(self._apis)
        if not apis_snapshot:
            return

        def _worker():
            for api in apis_snapshot:
                for hook in api._pause_hooks:
                    try:
                        hook(is_paused)
                    except Exception as e:
                        api.log(f"Ошибка в обработчике on_playback_paused: {e}")

        threading.Thread(target=_worker, daemon=True).start()
