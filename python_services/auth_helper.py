import webbrowser
import requests
from typing import Optional


class OAuthHelper:
    """
    Помощник авторизации v2.1:
    - Поддерживает вход в Яндекс Музыку через стандартное окно OAuth (без регистрации приложений разработчика).
    - Поддерживает автоматическое получение публичного веб-токена Spotify (Zero-Config),
      чтобы глобальный поиск и рекомендации работали без ввода Client ID / Client Secret.
    """

    YANDEX_OAUTH_URL = (
        "https://oauth.yandex.ru/authorize?response_type=token&client_id=23cabbbdc6cd418abb4b39c32c41195d"
    )
    SPOTIFY_ANON_TOKEN_URL = (
        "https://open.spotify.com/get_access_token?reason=transport&productType=web_player"
    )

    @staticmethod
    def open_yandex_oauth_page() -> str:
        webbrowser.open(OAuthHelper.YANDEX_OAUTH_URL)
        return OAuthHelper.YANDEX_OAUTH_URL

    @staticmethod
    def extract_token_from_input(raw_input: str) -> str:
        text = raw_input.strip()
        if "access_token=" in text:
            fragment = text.split("access_token=")[1]
            return fragment.split("&")[0].strip()
        return text

    @staticmethod
    def get_anonymous_spotify_web_token() -> Optional[str]:
        """
        Пытается получить публичный веб-токен Spotify Web Player без ключей разработчика.
        """
        try:
            headers = {
                "User-Agent": (
                    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                    "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36"
                )
            }
            resp = requests.get(OAuthHelper.SPOTIFY_ANON_TOKEN_URL, headers=headers, timeout=4)
            if resp.status_code == 200:
                data = resp.json()
                return data.get("accessToken")
        except Exception:
            pass
        return None
