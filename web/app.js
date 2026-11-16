// Dance App web UI.
//
// Two modes:
//   USE_FAKE_API = true  -> runs entirely in the browser with a fake server. Use it to build the page
//                           now. The "exported" video is the file you picked, so the preview works.
//   USE_FAKE_API = false -> talks to the real Cloud Run service at API_BASE (see the plan).

// const USE_FAKE_API = true;
// const API_BASE = "https://YOUR-SERVICE-URL.a.run.app"; // filled in after the Cloud Run deploy
const USE_FAKE_API = false;
const API_BASE = "http://localhost:8000";
const KEY_STORAGE = "danceApp.apiKey";
const POLL_MS = 1500;

const $ = (id) => document.getElementById(id);
const els = {
  form: $("job-form"),
  video: $("video"),
  bpm: $("bpm"),
  startTime: $("start-time"),
  skeleton: $("opt-skeleton"),
  mask: $("opt-mask"),
  split: $("opt-split"),
  hold: $("opt-hold"),
  filename: $("filename"),
  apiKey: $("api-key"),
  start: $("start"),
  progressSection: $("progress-section"),
  statusText: $("status-text"),
  progress: $("progress"),
  result: $("result"),
  preview: $("preview"),
  download: $("download"),
  error: $("error"),
};

// ---- Storage (per-browser convenience only; wrapped in try/catch in case it's blocked) ----
function loadApiKey() {
  try {
    return localStorage.getItem(KEY_STORAGE) || "";
  } catch {
    return "";
  }
}
function saveApiKey(key) {
  try {
    localStorage.setItem(KEY_STORAGE, key);
  } catch {
    /* storage blocked: the key just won't be remembered */
  }
}

// ---- API: fake (in-browser) and real (fetch) share the same four calls ----
const fakeApi = {
  // The file to "export" is kept here so the preview can play it.
  pendingFile: null,
  jobs: new Map(),

  async createUpload(file) {
    const jobId = "job-" + Math.random().toString(36).slice(2, 8);
    this.pendingFile = file;
    this.jobs.set(jobId, { status: "uploaded", startedAt: 0, done: 0, total: 100 });
    return { jobId, uploadUrl: "fake://upload" };
  },
  async upload(_url, file, onProgress) {
    // Fake a 1-second upload with progress.
    for (let p = 0; p <= 100; p += 10) {
      onProgress(p / 100);
      await sleep(100);
    }
    return file;
  },
  async startJob(jobId) {
    const job = this.jobs.get(jobId);
    if (!job) throw new Error("Unknown job");
    job.status = "queued";
    job.startedAt = Date.now();
    return { ok: true };
  },
  async getJob(jobId) {
    const job = this.jobs.get(jobId);
    if (!job) throw new Error("Unknown job");
    const elapsed = Date.now() - job.startedAt;
    if (elapsed < 1000) return { status: "queued" };
    if (elapsed < 6000) {
      const done = Math.round(((elapsed - 1000) / 5000) * 100);
      return { status: "running", done, total: 100 };
    }
    return {
      status: "done",
      done: 100,
      total: 100,
      downloadUrl: URL.createObjectURL(this.pendingFile),
    };
  },
};

const realApi = {
  headers(key) {
    return { "Content-Type": "application/json", "X-API-Key": key };
  },
  async createUpload(file) {
    const res = await fetch(`${API_BASE}/api/v1/uploads`, {
      method: "POST",
      headers: this.headers(currentKey),
      body: JSON.stringify({ filename: file.name, size: file.size, contentType: file.type }),
    });
    if (!res.ok) throw new Error(`Upload request failed (${res.status})`);
    return res.json(); // { jobId, uploadUrl }
  },
  upload(url, file, onProgress) {
    // XHR, not fetch, so we get upload progress events.
    return new Promise((resolve, reject) => {
      const xhr = new XMLHttpRequest();
      xhr.open("PUT", url);
      xhr.upload.onprogress = (e) => {
        if (e.lengthComputable) onProgress(e.loaded / e.total);
      };
      xhr.onload = () => (xhr.status < 300 ? resolve() : reject(new Error(`Upload failed (${xhr.status})`)));
      xhr.onerror = () => reject(new Error("Upload failed (network error)"));
      xhr.send(file);
    });
  },
  async startJob(jobId, options) {
    const res = await fetch(`${API_BASE}/api/v1/jobs/${jobId}/start`, {
      method: "POST",
      headers: this.headers(currentKey),
      body: JSON.stringify(options),
    });
    if (!res.ok) throw new Error(`Could not start the job (${res.status})`);
    return res.json();
  },
  async getJob(jobId) {
    const res = await fetch(`${API_BASE}/api/v1/jobs/${jobId}`, { headers: this.headers(currentKey) });
    if (!res.ok) throw new Error(`Status check failed (${res.status})`);
    return res.json();
  },
};

const api = USE_FAKE_API ? fakeApi : realApi;
let currentKey = "";

// ---- Helpers ----
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function showError(message) {
  els.error.textContent = message;
  els.error.hidden = !message;
}

function setBusy(busy) {
  els.start.disabled = busy;
  els.start.textContent = busy ? "Working…" : "Export MP4";
}

function setProgress(label, fraction) {
  els.progressSection.hidden = false;
  els.statusText.textContent = label;
  els.progress.value = Math.round(fraction * 100);
}

// Cleans up the typed name: no path characters, and it always ends in .mp4.
function outputName(raw) {
  const base = (raw || "dance-export").trim().replace(/[^A-Za-z0-9 _-]+/g, "").replace(/\s+/g, "-");
  return (base || "dance-export") + ".mp4";
}

// Returns an error message, or "" if the form is OK.
function validate() {
  if (!els.video.files || els.video.files.length === 0) return "Choose a video file first.";
  const bpm = Number(els.bpm.value);
  if (!Number.isFinite(bpm) || bpm < 20 || bpm > 400) return "BPM must be between 20 and 400.";
  const start = Number(els.startTime.value);
  if (!Number.isFinite(start) || start < 0) return "Start time can't be negative.";
  if (!USE_FAKE_API && !els.apiKey.value.trim() && !currentKey) return "Enter your API key.";
  return "";
}

// ---- Main flow ----
async function runExport(event) {
  event.preventDefault();
  showError("");
  els.result.hidden = true;

  const problem = validate();
  if (problem) return showError(problem);

  const file = els.video.files[0];
  const typedKey = els.apiKey.value.trim();
  if (typedKey) {
    currentKey = typedKey;
    saveApiKey(typedKey);
  }

  const options = {
    bpm: Number(els.bpm.value),
    startTime: Number(els.startTime.value),
    view: {
      skeleton: els.skeleton.checked,
      mask: els.mask.checked,
      split: els.split.checked,
      holdMask: els.hold.checked,
    },
    filename: outputName(els.filename.value),
  };

  setBusy(true);
  try {
    setProgress("Preparing upload…", 0);
    const { jobId, uploadUrl } = await api.createUpload(file);

    setProgress("Uploading video…", 0);
    await api.upload(uploadUrl, file, (f) => setProgress("Uploading video…", f * 0.3));

    setProgress("Starting export…", 0.3);
    await api.startJob(jobId, options);

    // Poll until the job finishes or fails.
    for (;;) {
      const job = await api.getJob(jobId);
      if (job.status === "done") {
        setProgress("Done", 1);
        showResult(job.downloadUrl, options.filename);
        return;
      }
      if (job.status === "failed") throw new Error(job.error || "The export failed.");
      const fraction = job.total ? job.done / job.total : 0;
      setProgress(job.status === "queued" ? "Waiting in queue…" : "Rendering…", 0.3 + fraction * 0.7);
      await sleep(POLL_MS);
    }
  } catch (err) {
    els.progressSection.hidden = true;
    showError(err.message || "Something went wrong.");
  } finally {
    setBusy(false);
  }
}

function showResult(url, filename) {
  els.preview.src = url;
  els.download.href = url;
  els.download.download = filename;
  els.result.hidden = false;
}

// ---- Start up ----
currentKey = loadApiKey();
if (currentKey) els.apiKey.placeholder = "Key saved in this browser";
if (USE_FAKE_API) {
  const note = document.createElement("p");
  note.className = "hint";
  note.textContent = "Test mode: no server is used. The 'export' is your own file.";
  els.form.prepend(note);
}
els.form.addEventListener("submit", runExport);
