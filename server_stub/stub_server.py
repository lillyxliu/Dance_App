"""Local stand-in for the Cloud Run service, for testing the web page over real HTTP.

It implements the same four endpoints the plan defines, but it does NOT render overlays: the "export"
is the uploaded file itself. Use it to test the page's upload, options, polling, and download flow.

Run it from the dance_app folder:
    py -3 server_stub\\stub_server.py

Environment variables (optional):
    PORT           default 8000
    DANCE_API_KEY  the key the page must send, default "dev-key"
"""

import json
import os
import tempfile
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

PORT = int(os.environ.get("PORT", "8000"))
API_KEY = os.environ.get("DANCE_API_KEY", "dev-key")
STORE = os.path.join(tempfile.gettempdir(), "dance-stub")
os.makedirs(STORE, exist_ok=True)

# How long the fake "render" takes, in seconds: queued for 1 s, then running for 5 s, then done.
QUEUE_S = 1.0
RUN_S = 5.0

jobs = {}  # jobId -> {"status", "startedAt", "options", "filename"}


class Handler(BaseHTTPRequestHandler):
    def _cors(self):
        # The page is served from another origin (e.g. localhost:8080 or file://), so allow it.
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, PUT, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type, X-API-Key")

    def _json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self._cors()
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _read_json(self):
        length = int(self.headers.get("Content-Length", "0") or 0)
        raw = self.rfile.read(length) if length else b""
        return json.loads(raw or b"{}")

    def _authorized(self):
        if self.headers.get("X-API-Key") == API_KEY:
            return True
        self._json(401, {"error": "Bad or missing API key"})
        return False

    def _job_or_404(self, job_id):
        job = jobs.get(job_id)
        if job is None:
            self._json(404, {"error": "Unknown job"})
        return job

    def do_OPTIONS(self):
        self.send_response(204)
        self._cors()
        self.end_headers()

    def do_POST(self):
        parts = urlparse(self.path).path.strip("/").split("/")
        # POST /api/v1/uploads
        if parts == ["api", "v1", "uploads"]:
            if not self._authorized():
                return
            self._read_json()
            job_id = "job-" + uuid.uuid4().hex[:8]
            jobs[job_id] = {"status": "awaiting-upload", "startedAt": 0.0, "options": {}, "filename": ""}
            return self._json(
                200,
                {"jobId": job_id, "uploadUrl": f"http://localhost:{PORT}/upload/{job_id}"},
            )
        # POST /api/v1/jobs/{id}/analyze: the real server detects the BPM; the stub always says 120.
        if len(parts) == 5 and parts[:3] == ["api", "v1", "jobs"] and parts[4] == "analyze":
            if not self._authorized():
                return
            if self._job_or_404(parts[3]) is None:
                return
            return self._json(200, {"bpm": 120.0, "firstBeat": 0.0, "confidence": 0.0})
        # POST /api/v1/jobs/{id}/start
        if len(parts) == 5 and parts[:3] == ["api", "v1", "jobs"] and parts[4] == "start":
            if not self._authorized():
                return
            job = self._job_or_404(parts[3])
            if job is None:
                return
            options = self._read_json()
            job.update(status="queued", startedAt=time.time(), options=options,
                       filename=options.get("filename", "export.mp4"))
            return self._json(202, {"ok": True})
        self._json(404, {"error": "Not found"})

    def do_PUT(self):
        parts = urlparse(self.path).path.strip("/").split("/")
        # PUT /upload/{id}: the page sends the video file here. The job id is the authorization,
        # like a signed URL in the real service, so no API key is needed.
        if len(parts) == 2 and parts[0] == "upload":
            job = self._job_or_404(parts[1])
            if job is None:
                return
            remaining = int(self.headers.get("Content-Length", "0") or 0)
            path = os.path.join(STORE, f"{parts[1]}.mp4")
            with open(path, "wb") as f:
                while remaining > 0:
                    chunk = self.rfile.read(min(65536, remaining))
                    if not chunk:
                        break
                    f.write(chunk)
                    remaining -= len(chunk)
            job["path"] = path
            self.send_response(200)
            self._cors()
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self._json(404, {"error": "Not found"})

    def do_GET(self):
        parts = urlparse(self.path).path.strip("/").split("/")
        # GET /api/v1/jobs/{id}
        if len(parts) == 4 and parts[:3] == ["api", "v1", "jobs"]:
            if not self._authorized():
                return
            job = self._job_or_404(parts[3])
            if job is None:
                return
            if job["status"] != "queued" and job["status"] != "running" and job["status"] != "done":
                return self._json(200, {"status": job["status"]})
            elapsed = time.time() - job["startedAt"]
            if elapsed < QUEUE_S:
                return self._json(200, {"status": "queued"})
            if elapsed < QUEUE_S + RUN_S:
                done = int((elapsed - QUEUE_S) / RUN_S * 100)
                return self._json(200, {"status": "running", "done": done, "total": 100})
            return self._json(200, {
                "status": "done",
                "done": 100,
                "total": 100,
                "downloadUrl": f"http://localhost:{PORT}/files/{parts[3]}",
                "cutouts": [],  # the stub doesn't make cutouts
            })
        # GET /files/{id}: the finished video. Like a signed URL, the link itself is the authorization,
        # since a <video> tag or a download link can't send headers.
        if len(parts) == 2 and parts[0] == "files":
            job = self._job_or_404(parts[1])
            if job is None or not job.get("path"):
                return self._json(404, {"error": "No file for this job"})
            with open(job["path"], "rb") as f:
                data = f.read()
            self.send_response(200)
            self._cors()
            self.send_header("Content-Type", "video/mp4")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        self._json(404, {"error": "Not found"})


if __name__ == "__main__":
    print(f"Stub server on http://localhost:{PORT}  (key: {API_KEY})  files in {STORE}")
    ThreadingHTTPServer(("localhost", PORT), Handler).serve_forever()
