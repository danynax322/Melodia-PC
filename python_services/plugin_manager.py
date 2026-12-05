import os
import json
import importlib.util
import threading
from typing import Any, Callable, Dict, List, Set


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
        self._disabled: Set[str] = set()
        self._apis: List[PluginAPI] = []
        self._loaded_names: List[str] = []
        self._manifests: List[Dict[str, Any]] = []
        self._lock = threading.Lock()
        self.reload_plugins()

    def set_disabled_plugins(self, disabled_list: List[str]) -> List[str]:
        with self._lock:
            self._disabled = {str(x).strip() for x in (disabled_list or []) if str(x).strip()}
        return self.reload_plugins()

    def set_plugin_enabled(self, plugin_name: str, enabled: bool) -> List[str]:
        clean = str(plugin_name).strip()
        with self._lock:
            if enabled:
                self._disabled.discard(clean)
            else:
                self._disabled.add(clean)
        return self.reload_plugins()

    def list_plugin_manifests(self) -> List[Dict[str, Any]]:
        with self._lock:
            return [dict(m) for m in self._manifests]

    def _load_python_entry(self, mod_name: str, full_path: str, loaded_apis: List[PluginAPI], loaded_names: List[str]) -> None:
        try:
            spec = importlib.util.spec_from_file_location(f"melodia_plugin_{mod_name}", full_path)
            if spec is None or spec.loader is None:
                return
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
                self._log(f"[Plugins] Ошибка загрузки '{full_path}': {e}")

    def reload_plugins(self) -> List[str]:
        os.makedirs(self.plugins_dir, exist_ok=True)
        loaded_apis: List[PluginAPI] = []
        loaded_names: List[str] = []
        discovered_manifests: List[Dict[str, Any]] = []

        with self._lock:
            disabled_snap = set(self._disabled)

        for entry_name in sorted(os.listdir(self.plugins_dir)):
            full_path = os.path.join(self.plugins_dir, entry_name)

            # 1. Пакеты плагинов с манифестом plugins/<dir>/plugin.json
            if os.path.isdir(full_path):
                manifest_path = os.path.join(full_path, "plugin.json")
                if not os.path.isfile(manifest_path):
                    continue
                try:
                    with open(manifest_path, "r", encoding="utf-8") as mf:
                        manifest = json.load(mf)
                    pid = str(manifest.get("id") or entry_name).strip()
                    ptype = str(manifest.get("type") or "extension").strip()
                    entry_rel = str(manifest.get("entry") or "").strip()
                    manifest["id"] = pid
                    manifest["type"] = ptype
                    manifest["enabled"] = pid not in disabled_snap
                    discovered_manifests.append(manifest)

                    if pid in disabled_snap:
                        continue
                    if ptype == "extension" and entry_rel:
                        entry_abs = os.path.join(full_path, entry_rel)
                        if os.path.isfile(entry_abs):
                            self._load_python_entry(pid, entry_abs, loaded_apis, loaded_names)
                except Exception as e:
                    if self._log:
                        self._log(f"[Plugins] Ошибка чтения манифеста '{manifest_path}': {e}")
                continue

            # 2. Одиночные .py плагины в корне plugins/
            if not entry_name.endswith(".py") or entry_name.startswith("_"):
                continue
            mod_name = os.path.splitext(entry_name)[0]
            discovered_manifests.append({
                "id": mod_name,
                "name": mod_name,
                "type": "extension",
                "entry": entry_name,
                "enabled": mod_name not in disabled_snap,
            })
            if mod_name in disabled_snap:
                continue
            self._load_python_entry(mod_name, full_path, loaded_apis, loaded_names)

        with self._lock:
            self._apis = loaded_apis
            self._loaded_names = loaded_names
            self._manifests = discovered_manifests
        return list(loaded_names)

    def dispatch_track_started(self, track_info: Dict[str, Any]) -> None:
        with self._lock:
            apis = list(self._apis)
        if not apis:
            return

        def _w():
            for api in apis:
                for h in api._track_hooks:
                    try:
                        h(dict(track_info))
                    except Exception as e:
                        api.log(f"Ошибка hook: {e}")

        threading.Thread(target=_w, daemon=True).start()

    def dispatch_playback_paused(self, is_paused: bool) -> None:
        with self._lock:
            apis = list(self._apis)
        if not apis:
            return

        def _w():
            for api in apis:
                for h in api._pause_hooks:
                    try:
                        h(is_paused)
                    except Exception as e:
                        api.log(f"Ошибка hook: {e}")

        threading.Thread(target=_w, daemon=True).start()
