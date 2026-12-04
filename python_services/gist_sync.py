import json
import re
import socket
import time
from typing import Any, Dict, Optional
from urllib.parse import urlsplit
import requests


class GitHubGistSync:
    GIST_FILENAME = "melodia_sync.json"
    API_BASE = "https://api.github.com/gists"
    REQ_TIMEOUT = (8.0, 15.0)

    @classmethod
    def _without_credentials(cls, value: Any) -> Any:
        if isinstance(value, dict):
            result = {}
            for key, item in value.items():
                normalized = re.sub(r"[^a-z0-9]", "", key.lower())
                if (any(part in normalized for part in
                        ("token", "secret", "password", "credential", "apikey", "authorization"))
                        or normalized in {"useravatarpath", "wallpaperpath", "downloadfolder", "coverpath"}):
                    continue
                if isinstance(item, str) and normalized in {"url", "coverurl"}:
                    if re.match(r"^(?:file:|/|\\|[A-Za-z]:[/\\])", item, re.IGNORECASE):
                        continue
                    if re.match(r"^https?://", item, re.IGNORECASE):
                        try:
                            parsed = urlsplit(item)
                            if (parsed.username or parsed.password or parsed.hostname in
                                    {"localhost", "127.0.0.1", "::1"}):
                                continue
                        except ValueError:
                            continue
                        if re.search(r"(?:^|&)(?:access_token|token|key|signature|x-amz-signature)=",
                                     parsed.query, re.IGNORECASE):
                            continue
                result[key] = cls._without_credentials(item)
            return result
        if isinstance(value, list):
            return [cls._without_credentials(item) for item in value]
        return value

    @staticmethod
    def extract_gist_id(raw_gist_id: str) -> str:
        s = (raw_gist_id or "").strip()
        if not s:
            return ""
        m = re.search(r"gist\.github\.com/(?:[^/]+/)?([0-9a-fA-F]{20,40})", s)
        if m:
            return m.group(1)
        return s.strip("/")

    @staticmethod
    def _headers(token: str) -> Dict[str, str]:
        h = {
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2022-11-28",
            "User-Agent": "Melodia-CloudSync/1.0.0",
        }
        tok = (token or "").strip()
        if tok:
            h["Authorization"] = f"Bearer {tok}"
        return h

    @staticmethod
    def _explain_http_error(resp: requests.Response, default_prefix: str) -> str:
        code = resp.status_code
        api_msg = ""
        try:
            api_msg = str((resp.json() or {}).get("message") or "").strip()
        except Exception:
            api_msg = resp.text[:140].strip()

        scopes = resp.headers.get("X-OAuth-Scopes", "")
        if code == 401:
            return "Ошибка GitHub (401): неверный или просроченный Personal Access Token."
        if code == 403:
            return f"Ошибка GitHub (403): доступ запрещён ({api_msg or 'проверьте права токена gist / rate limit'})."
        if code == 404:
            scope_hint = f" [Scopes: {scopes}]" if scopes else ""
            return f"Ошибка GitHub (404): Gist не найден или у токена нет права 'gist'{scope_hint}."
        if code == 422:
            return f"Ошибка GitHub (422): некорректные данные Gist ({api_msg})."
        return f"{default_prefix} (HTTP {code}{': ' + api_msg if api_msg else ''})"

    @classmethod
    def check_connection(cls, github_token: str = "") -> Dict[str, Any]:
        """
        Диагностика подключения к GitHub:
        1. DNS разрешение api.github.com
        2. HTTPS / TLS соединение с api.github.com
        3. Проверка API и прав токена (X-OAuth-Scopes)
        """
        try:
            _, _, ip_list = socket.gethostbyname_ex("api.github.com")
            resolved_ip = ip_list[0] if ip_list else "unknown"
        except Exception as dns_err:
            return {
                "ok": False,
                "stage": "DNS",
                "message": f"Ошибка DNS для api.github.com: {dns_err} (проверьте интернет или DNS-сервер)",
            }

        tok = (github_token or "").strip()
        try:
            url = "https://api.github.com/user" if tok else "https://api.github.com/zen"
            resp = requests.get(url, headers=cls._headers(tok), timeout=cls.REQ_TIMEOUT)
            if resp.status_code == 200:
                if tok:
                    login = str((resp.json() or {}).get("login") or "GitHub User")
                    scopes = resp.headers.get("X-OAuth-Scopes", "")
                    has_gist = "gist" in [s.strip() for s in scopes.split(",")] if scopes else True
                    if not has_gist:
                        return {
                            "ok": False,
                            "stage": "AUTH_SCOPE",
                            "message": f"GitHub доступен (DNS={resolved_ip}, аккаунт={login}), но у токена отсутствует право 'gist' (текущие: {scopes or 'none'}).",
                        }
                    return {
                        "ok": True,
                        "stage": "OK",
                        "message": f"GitHub API доступен (DNS={resolved_ip}, TLS=OK, аккаунт={login}, scope=gist).",
                    }
                return {
                    "ok": True,
                    "stage": "OK",
                    "message": f"GitHub API доступен (DNS={resolved_ip}, HTTPS/TLS=OK). Укажите токен с правом 'gist' для синхронизации.",
                }
            return {
                "ok": False,
                "stage": "API",
                "message": cls._explain_http_error(resp, "GitHub API ответил ошибкой"),
            }
        except requests.exceptions.SSLError as ssl_err:
            return {"ok": False, "stage": "TLS", "message": f"Ошибка TLS/SSL при подключении к GitHub: {ssl_err}"}
        except requests.Timeout:
            return {"ok": False, "stage": "TIMEOUT", "message": "Таймаут HTTPS-соединения с api.github.com (15 сек)"}
        except Exception as net_err:
            return {"ok": False, "stage": "NETWORK", "message": f"Сетевая ошибка при подключении к GitHub: {net_err}"}

    @classmethod
    def upload_profile(cls, github_token: str, gist_id: str, payload: Dict[str, Any]) -> Dict[str, Any]:
        tok = (github_token or "").strip()
        gid = cls.extract_gist_id(gist_id)
        if not tok:
            return {"ok": False, "gist_id": gid, "message": "Укажите GitHub Personal Access Token (право: gist)"}

        sync_doc = cls._without_credentials(payload)
        sync_doc["schema_version"] = "melodia_sync_0.5"
        sync_doc["updated_at_unix"] = int(time.time())
        sync_doc["updated_at_iso"] = time.strftime("%Y-%m-%d %H:%M:%S")

        body = {
            "description": "Melodia Cloud Profile & Library Sync (PC <-> Android)",
            "files": {cls.GIST_FILENAME: {"content": json.dumps(sync_doc, ensure_ascii=False, indent=2)}},
        }
        try:
            if gid:
                resp = requests.patch(
                    f"{cls.API_BASE}/{gid}",
                    headers=cls._headers(tok),
                    json=body,
                    timeout=cls.REQ_TIMEOUT,
                )
            else:
                create_body = dict(body, public=False)
                resp = requests.post(
                    cls.API_BASE,
                    headers=cls._headers(tok),
                    json=create_body,
                    timeout=cls.REQ_TIMEOUT,
                )

            if resp.status_code in (200, 201):
                new_id = str(resp.json().get("id", gid))
                return {"ok": True, "gist_id": new_id, "message": f"Профиль сохранён в GitHub Gist ({new_id[:10]}...)"}
            return {"ok": False, "gist_id": gid, "message": cls._explain_http_error(resp, "Ошибка сохранения Gist")}
        except requests.exceptions.SSLError as ssl_err:
            return {"ok": False, "gist_id": gid, "message": f"Ошибка TLS/SSL GitHub Gist: {ssl_err}"}
        except requests.Timeout:
            return {"ok": False, "gist_id": gid, "message": "Таймаут подключения к GitHub Gist (15 сек)"}
        except Exception as e:
            return {"ok": False, "gist_id": gid, "message": f"Сетевая ошибка Gist: {e}"}

    @classmethod
    def download_profile(cls, github_token: str, gist_id: str) -> Dict[str, Any]:
        tok = (github_token or "").strip()
        gid = cls.extract_gist_id(gist_id)
        if not gid:
            return {"ok": False, "message": "Укажите Secret Gist ID (или ссылку на Gist)"}

        headers = cls._headers(tok)
        try:
            resp = requests.get(f"{cls.API_BASE}/{gid}", headers=headers, timeout=cls.REQ_TIMEOUT)
            if resp.status_code != 200:
                return {"ok": False, "message": cls._explain_http_error(resp, "Ошибка загрузки Gist")}
            files = resp.json().get("files") or {}
            file_obj: Optional[Dict[str, Any]] = files.get(cls.GIST_FILENAME) or (next(iter(files.values())) if files else None)
            if not file_obj:
                return {"ok": False, "message": "Файл melodia_sync.json не найден в Gist"}
            raw = file_obj.get("content", "")
            if file_obj.get("truncated"):
                raw_url = file_obj.get("raw_url", "")
                origin = urlsplit(raw_url)
                if origin.scheme != "https" or origin.netloc != "gist.githubusercontent.com":
                    return {"ok": False, "message": "Некорректный адрес полного файла Gist"}
                r2 = requests.get(raw_url, timeout=cls.REQ_TIMEOUT)
                if r2.status_code != 200:
                    return {"ok": False, "message": "Не удалось загрузить полный файл Gist"}
                raw = r2.text
            parsed = json.loads(raw)
            if not isinstance(parsed, dict):
                return {"ok": False, "message": "Некорректный формат профиля Melodia"}
            return {"ok": True, "gist_id": gid, "data": cls._without_credentials(parsed),
                    "message": "Профиль загружен из GitHub Gist"}
        except requests.exceptions.SSLError as ssl_err:
            return {"ok": False, "message": f"Ошибка TLS/SSL GitHub Gist: {ssl_err}"}
        except requests.Timeout:
            return {"ok": False, "message": "Таймаут загрузки из GitHub Gist (15 сек)"}
        except Exception as e:
            return {"ok": False, "message": f"Ошибка Gist: {e}"}
