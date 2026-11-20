// Dance App web UI.
//
// Two modes:
//   USE_FAKE_API = true  -> runs entirely in the browser with a fake server. Use it to build the page
//                           now. The "exported" video is the file you picked, so the preview works.
//   USE_FAKE_API = false -> talks to the real server at API_BASE (local DanceServer, or Cloud Run later).
//
// Flow: picking a video uploads it straight away and asks the server for its BPM, which fills in the
// BPM and start-time fields as a recommendation. Export then starts the job on that upload.

// const USE_FAKE_API = true;
// const API_BASE = "https://YOUR-SERVICE-URL.a.run.app"; // filled in after the Cloud Run deploy
const USE_FAKE_API = false;
const API_BASE = "http://localhost:8000";
const KEY_STORAGE = "danceApp.apiKey";
const POLL_MS = 1000;

const $ = (id) => document.getElementById(id);
const els = {
  form: $("job-form"),
  video: $("video"),
  bpm: $("bpm"),
  startTime: $("start-time"),
  bpmHint: $("bpm-hint"),
  skeleton: $("opt-skeleton"),
  mask: $("opt-mask"),
  split: $("opt-split"),
  hold: $("opt-hold"),
  cutout: $("opt-cutout"),
  cutouts: $("opt-cutouts"),
  filename: $("filename"),
  apiKey: $("api-key"),
  start: $("start"),
  progressSection: $("progress-section"),
  statusText: $("status-text"),
  progress: $("progress"),
  result: $("result"),
  preview: $("preview"),
  download: $("download"),
  cutoutSection: $("cutouts"),
  cutoutGrid: $("cutout-grid"),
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

// ---- API: fake (in-browser) and real (fetch) share the same calls ----
const fakeApi = {
  // The file to "export" is kept here so the preview can play it.
  pendingFile: null,
  jobs: new Map(),

  async createUpload(file) {
    const jobId = "job-" + Math.random().toString(36).slice(2, 8);
    this.pendingFile = file;
    this.jobs.set(jobId, { status: "uploaded", startedAt: 0 });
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
  async analyze() {
    await sleep(300);
    return { bpm: null, message: "BPM detection needs the server (test mode)" };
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
    // Walks through the real server's stages, so the progress display can be tried without it.
    const elapsed = Date.now() - job.startedAt;
    const count = (from, span, total) => Math.min(total, Math.round(((elapsed - from) / span) * total));
    if (elapsed < 500) return { status: "queued" };
    if (elapsed < 1000) return { status: "preparing" };
    if (elapsed < 3000) return { status: "finding-poses", done: count(1000, 2000, 45), total: 45 };
    if (elapsed < 6000) return { status: "rendering", done: count(3000, 3000, 614), total: 614 };
    if (elapsed < 7000) return { status: "finishing" };
    return { status: "done", downloadUrl: URL.createObjectURL(this.pendingFile), cutouts: [] };
  },
};

const realApi = {
  headers() {
    return { "Content-Type": "application/json", "X-API-Key": currentKey };
  },
  async createUpload(file) {
    const res = await fetch(`${API_BASE}/api/v1/uploads`, {
      method: "POST",
      headers: this.headers(),
      body: JSON.stringify({ filename: file.name, size: file.size, contentType: file.type }),
    });
    if (res.status === 401) throw new Error("The API key wasn't accepted.");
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
  async analyze(jobId) {
    const res = await fetch(`${API_BASE}/api/v1/jobs/${jobId}/analyze`, { method: "POST", headers: this.headers() });
    if (!res.ok) throw new Error(`BPM detection failed (${res.status})`);
    return res.json(); // { bpm, firstBeat, confidence } or { bpm: null, message }
  },
  async startJob(jobId, options) {
    const res = await fetch(`${API_BASE}/api/v1/jobs/${jobId}/start`, {
      method: "POST",
      headers: this.headers(),
      body: JSON.stringify(options),
    });
    if (!res.ok) throw new Error(`Could not start the job (${res.status})`);
    return res.json();
  },
  async getJob(jobId) {
    const res = await fetch(`${API_BASE}/api/v1/jobs/${jobId}`, { headers: this.headers() });
    if (!res.ok) throw new Error(`Status check failed (${res.status})`);
    return res.json();
  },
};

const api = USE_FAKE_API ? fakeApi : realApi;
let currentKey = "";
// The upload of the video picked now: { file, jobId }. Set once it's on the server.
let uploaded = null;
let busy = false;

// ---- Helpers ----
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function showError(message) {
  els.error.textContent = message;
  els.error.hidden = !message;
}

function setBusy(value, label = "Working…") {
  busy = value;
  els.start.disabled = value;
  els.video.disabled = value;
  els.start.textContent = value ? label : "Export MP4";
}

function setProgress(label, fraction) {
  els.progressSection.hidden = false;
  els.statusText.textContent = label;
  els.progress.value = Math.round(fraction * 100);
}

function setBpmHint(text) {
  els.bpmHint.textContent = text;
  els.bpmHint.hidden = !text;
}

// Takes the key from the field (saving it in this browser) if one was typed.
function useTypedKey() {
  const typed = els.apiKey.value.trim();
  if (typed) {
    currentKey = typed;
    saveApiKey(typed);
  }
  return USE_FAKE_API || Boolean(currentKey);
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

// Uploads `file`, then (when `detect` is set) asks for its BPM and fills in the recommendation.
async function uploadVideo(file, detect) {
  setProgress("Preparing upload…", 0);
  const { jobId, uploadUrl } = await api.createUpload(file);
  await api.upload(uploadUrl, file, (f) => setProgress("Uploading video…", f));
  uploaded = { file, jobId };
  if (!detect) return;

  setProgress("Detecting the BPM…", 1);
  const result = await api.analyze(jobId);
  if (result.bpm) {
    els.bpm.value = result.bpm.toFixed(2);
    els.startTime.value = result.firstBeat.toFixed(3);
    const unsure = result.confidence < 0.2 ? " The beat isn't clear: check it by ear." : "";
    setBpmHint(
      `Detected ${result.bpm.toFixed(1)} BPM, first beat at ${result.firstBeat.toFixed(2)} s. ` +
        `If it's half or double what you dance to, change it.${unsure}`
    );
  } else {
    setBpmHint(result.message || "Couldn't find a steady beat: set the BPM yourself.");
  }
}

// Picking a video: upload it and recommend a BPM right away.
async function onVideoPicked() {
  showError("");
  setBpmHint("");
  uploaded = null;
  els.result.hidden = true;
  const file = els.video.files && els.video.files[0];
  if (!file) return;
  if (!useTypedKey()) {
    setBpmHint("Enter your API key to detect the BPM automatically.");
    return;
  }

  setBusy(true, "Uploading…");
  try {
    await uploadVideo(file, true);
    els.progressSection.hidden = true;
  } catch (err) {
    els.progressSection.hidden = true;
    showError(err.message || "Something went wrong.");
  } finally {
    setBusy(false);
  }
}

// The server's stages after Export, in order: what each says (given done/total, when it counts
// something) and how much of the progress bar it takes. Saving cutouts only happens when asked for.
const STAGES = [
  { status: "queued", share: 0, say: () => "Waiting in the queue…" },
  { status: "preparing", share: 0.02, say: () => "Getting the video ready…" },
  {
    status: "finding-poses",
    share: 0.33,
    say: (d, t) => (t ? `Finding the dancer's poses (${d} / ${t} keyframes)…` : "Finding the dancer's poses…"),
  },
  { status: "rendering", share: 0.5, say: (d, t) => (t ? `Rendering frame ${d} / ${t}…` : "Rendering…") },
  { status: "finishing", share: 0.05, say: () => "Adding the audio and finishing the video…" },
  {
    status: "saving-cutouts",
    share: 0.1,
    cutoutsOnly: true,
    say: (d, t) => (t ? `Saving dancer cutouts (${d} / ${t})…` : "Saving dancer cutouts…"),
  },
];

// Label and bar position (0..1) for a job status, given which stages this export goes through.
function describeStage(job, withCutouts) {
  const stages = STAGES.filter((s) => s.status !== "queued" && (!s.cutoutsOnly || withCutouts));
  const totalShare = stages.reduce((sum, s) => sum + s.share, 0);
  const index = stages.findIndex((s) => s.status === job.status);
  if (index < 0) {
    const queued = job.status === "queued";
    return { label: queued ? STAGES[0].say() : "Working…", fraction: 0 };
  }
  const before = stages.slice(0, index).reduce((sum, s) => sum + s.share, 0);
  const stage = stages[index];
  const within = job.total ? Math.min(1, job.done / job.total) : 0;
  return {
    label: `Step ${index + 1} of ${stages.length}: ${stage.say(job.done, job.total)}`,
    fraction: (before + within * stage.share) / totalShare,
  };
}

async function runExport(event) {
  event.preventDefault();
  showError("");
  els.result.hidden = true;

  const problem = validate();
  if (problem) return showError(problem);
  useTypedKey();

  const file = els.video.files[0];
  const options = {
    bpm: Number(els.bpm.value),
    startTime: Number(els.startTime.value),
    view: {
      skeleton: els.skeleton.checked,
      mask: els.mask.checked,
      split: els.split.checked,
      holdMask: els.hold.checked,
      cutout: els.cutout.checked,
    },
    filename: outputName(els.filename.value),
    cutouts: els.cutouts.checked,
  };

  setBusy(true);
  try {
    // Usually uploaded when it was picked; if not (no key then), upload now without touching the BPM.
    if (!uploaded || uploaded.file !== file) await uploadVideo(file, false);
    const { jobId } = uploaded;

    setProgress("Starting export…", 0);
    await api.startJob(jobId, options);

    // Poll until the job finishes or fails. The bar never goes backwards.
    let shown = 0;
    for (;;) {
      const job = await api.getJob(jobId);
      if (job.status === "done") {
        setProgress("Done", 1);
        showResult(job, options.filename);
        return;
      }
      if (job.status === "failed") throw new Error(job.error || "The export failed.");
      const { label, fraction } = describeStage(job, options.cutouts);
      shown = Math.max(shown, fraction);
      setProgress(label, shown);
      await sleep(POLL_MS);
    }
  } catch (err) {
    els.progressSection.hidden = true;
    showError(err.message || "Something went wrong.");
  } finally {
    setBusy(false);
  }
}

function showResult(job, filename) {
  els.preview.src = job.downloadUrl;
  els.download.href = job.downloadUrl;
  els.download.download = filename;

  els.cutoutGrid.replaceChildren();
  const cutouts = job.cutouts || [];
  for (const [i, cutout] of cutouts.entries()) {
    const link = document.createElement("a");
    link.href = cutout.url;
    link.download = cutout.name;
    link.title = `Download ${cutout.name}`;
    const img = document.createElement("img");
    img.src = cutout.url;
    img.alt = `Dancer cutout ${i + 1}`;
    img.loading = "lazy";
    link.append(img);
    els.cutoutGrid.append(link);
  }
  els.cutoutSection.hidden = cutouts.length === 0;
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
els.video.addEventListener("change", onVideoPicked);
// A key typed after picking the video: upload and detect then.
els.apiKey.addEventListener("change", () => {
  if (!busy && !uploaded && els.video.files && els.video.files.length > 0) onVideoPicked();
});
// The hold option only means something with the split view.
const syncSplitOptions = () => {
  els.hold.disabled = !els.split.checked;
  els.cutout.disabled = !els.split.checked;
};
els.split.addEventListener("change", syncSplitOptions);
syncSplitOptions();
els.form.addEventListener("submit", runExport);
