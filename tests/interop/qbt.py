"""A stock qbittorrent-nox started in a throwaway profile, driven through its WebUI API v2 (stdlib only)."""
import http.cookiejar
import json
import os
import shutil
import socket
import subprocess
import time
import urllib.parse
import urllib.request


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Qbt:
    def __init__(self, binary, work, bt_port, webui_port=None):
        self.work = work
        self.webui_port = webui_port or free_port()
        self.bt_port = bt_port
        self.base = f"http://127.0.0.1:{self.webui_port}"
        shutil.rmtree(work, ignore_errors=True)
        conf_dir = os.path.join(work, "qBittorrent", "config")
        os.makedirs(conf_dir)
        # Localhost needs no login; DHT/LSD/UPnP off; any number of connections from one IP (both peers are local).
        with open(os.path.join(conf_dir, "qBittorrent.conf"), "w") as f:
            f.write(
                "[LegalNotice]\nAccepted=true\n\n"
                "[BitTorrent]\n"
                f"Session\\Port={bt_port}\n"
                "Session\\DHTEnabled=false\nSession\\LSDEnabled=false\nSession\\PeXEnabled=false\n"
                "Session\\MultiConnectionsPerIp=true\nSession\\QueueingSystemEnabled=false\n"
                f"Session\\DefaultSavePath={os.path.join(work, 'downloads')}\n\n"
                "[Network]\nPortForwardingEnabled=false\n\n"
                "[Preferences]\n"
                f"WebUI\\Port={self.webui_port}\nWebUI\\LocalHostAuth=false\nWebUI\\HostHeaderValidation=false\n"
                "WebUI\\CSRFProtection=false\n"
            )
        self.log = open(os.path.join(work, "qbt.log"), "w")
        self.proc = subprocess.Popen(
            [binary, f"--profile={work}", "--confirm-legal-notice"], stdout=self.log, stderr=subprocess.STDOUT
        )
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))
        for _ in range(100):
            try:
                self.get("app/version")
                return
            except OSError:
                time.sleep(0.2)
        raise RuntimeError("qbittorrent-nox didn't start; see " + self.log.name)

    def get(self, path, **params):
        url = f"{self.base}/api/v2/{path}"
        if params:
            url += "?" + urllib.parse.urlencode(params)
        with self.opener.open(url, timeout=10) as r:
            body = r.read().decode()
        try:
            return json.loads(body)
        except ValueError:
            return body

    def post(self, path, data=None, files=None):
        url = f"{self.base}/api/v2/{path}"
        if files:
            boundary = "----xqb" + str(time.time_ns())
            parts = []
            for k, v in (data or {}).items():
                parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode())
            for k, (name, content) in files.items():
                parts.append(
                    f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"; filename="{name}"\r\n'
                    "Content-Type: application/x-bittorrent\r\n\r\n".encode() + content + b"\r\n"
                )
            parts.append(f"--{boundary}--\r\n".encode())
            req = urllib.request.Request(url, data=b"".join(parts))
            req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
        else:
            req = urllib.request.Request(url, data=urllib.parse.urlencode(data or {}).encode())
        with self.opener.open(req, timeout=10) as r:
            return r.read().decode()

    def torrents(self):
        return self.get("torrents/info")

    def stop(self):
        if self.proc.poll() is None:
            try:
                self.post("app/shutdown")
                self.proc.wait(10)
            except Exception:
                self.proc.kill()
        self.log.close()
