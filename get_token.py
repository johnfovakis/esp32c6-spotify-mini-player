#!/usr/bin/env python3
"""
Helper script to obtain an initial Spotify OAuth Refresh Token for ESP32-C6 Spotify Mini Player.

Setup in Spotify Developer Dashboard (https://developer.spotify.com/dashboard):
1. Create an App (or open an existing one).
2. Add Redirect URI: http://127.0.0.1:8888/callback
3. Copy your Client ID and Client Secret.
4. Run: python get_token.py
"""

import base64
import http.server
import json
import urllib.parse
import urllib.request
import webbrowser

REDIRECT_URI = "http://127.0.0.1:8888/callback"
SCOPES = "user-read-currently-playing user-read-playback-state user-modify-playback-state"


class CallbackHandler(http.server.BaseHTTPRequestHandler):
    auth_code = None
    error = None

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path != "/callback":
            self.send_response(404)
            self.end_headers()
            return

        params = urllib.parse.parse_qs(parsed.query)
        if "code" in params:
            CallbackHandler.auth_code = params["code"][0]
            body = b"<h1>Authorization successful!</h1><p>You can close this tab and return to the terminal.</p>"
            self.send_response(200)
        else:
            CallbackHandler.error = params.get("error", ["unknown_error"])[0]
            body = f"<h1>Authorization failed: {CallbackHandler.error}</h1>".encode()
            self.send_response(400)

        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, format, *args):
        pass


def main():
    print("=== Spotify Refresh Token Helper ===")
    print(f"Make sure '{REDIRECT_URI}' is added in your Spotify App Redirect URIs.\n")

    client_id = input("Enter SPOTIFY_CLIENT_ID: ").strip()
    client_secret = input("Enter SPOTIFY_CLIENT_SECRET: ").strip()

    if not client_id or not client_secret:
        print("Client ID and Client Secret are required.")
        return

    auth_params = urllib.parse.urlencode({
        "client_id": client_id,
        "response_type": "code",
        "redirect_uri": REDIRECT_URI,
        "scope": SCOPES,
    })
    auth_url = f"https://accounts.spotify.com/authorize?{auth_params}"

    server = http.server.HTTPServer(("127.0.0.1", 8888), CallbackHandler)
    print("\nOpening browser for Spotify login...")
    print(f"If it doesn't open automatically, visit:\n{auth_url}\n")
    webbrowser.open(auth_url)

    while CallbackHandler.auth_code is None and CallbackHandler.error is None:
        server.handle_request()
    server.server_close()

    if CallbackHandler.error:
        print(f"Error during authorization: {CallbackHandler.error}")
        return

    creds = f"{client_id}:{client_secret}".encode("utf-8")
    b64_creds = base64.b64encode(creds).decode("ascii")

    data = urllib.parse.urlencode({
        "grant_type": "authorization_code",
        "code": CallbackHandler.auth_code,
        "redirect_uri": REDIRECT_URI,
    }).encode("utf-8")

    req = urllib.request.Request(
        "https://accounts.spotify.com/api/token",
        data=data,
        headers={
            "Authorization": f"Basic {b64_creds}",
            "Content-Type": "application/x-www-form-urlencoded",
        },
        method="POST",
    )

    try:
        with urllib.request.urlopen(req) as resp:
            tokens = json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        print(f"Token exchange failed (HTTP {e.code}): {e.read().decode('utf-8', errors='replace')}")
        return

    refresh_token = tokens.get("refresh_token")
    if refresh_token:
        print("\n=== SUCCESS ===")
        print("Paste these into main/main.c:\n")
        print(f'#define SPOTIFY_CLIENT_ID       "{client_id}"')
        print(f'#define SPOTIFY_CLIENT_SECRET   "{client_secret}"')
        print(f'#define SPOTIFY_REFRESH_TOKEN   "{refresh_token}"')
    else:
        print("No refresh_token returned:", tokens)


if __name__ == "__main__":
    main()
