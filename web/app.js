// ChoreoExport web UI.
//
// Two modes:
//   USE_FAKE_API = true  -> runs entirely in the browser with a fake server. Use it to build the page
//                           now. The "exported" video is the file you picked, so the preview works.
//   USE_FAKE_API = false -> talks to the real server at API_BASE (local DanceServer, or Cloud Run later).
//
// Flow: picking a video uploads it straight away and asks the server for its BPM, which fills in the
// BPM and first-beat fields as a recommendation. Export then starts the job on that upload. The API key
// lives in the Settings dialog. The preview card sketches the chosen overlays (preview.js).

// const USE_FAKE_API = true;
// const API_BASE = "https://YOUR-SERVICE-URL.a.run.app"; // filled in after the Cloud Run deploy
const USE_FAKE_API = false;
const API_BASE = "http://localhost:8000";
const KEY_STORAGE = "danceApp.apiKey";
const POLL_MS = 1000;

const $ = (id) => document.getElementById(id);
const els = {
  form: $("job-form"),
  dropzone: $("dropzone"),
  video: $("video"),
  fileName: $("file-name"),
  fileMeta: $("file-meta"),
  uploadChip: $("upload-chip"),
  bpm: $("bpm"),
  bpmHalf: $("bpm-half"),
  bpmDouble: $("bpm-double"),
  startTime: $("start-time"),
  bpmHint: $("bpm-hint"),
  skeleton: $("opt-skeleton"),
  mask: $("opt-mask"),
  layoutDancer: $("layout-dancer"),
  layoutSplit: $("layout-split"),
  layoutVideo: $("layout-video"),
  laneOptions: $("lane-options"),
  hold: $("opt-hold"),
  paneMask: $("pane-mask"),
  cutout: $("pane-cutout"),
  cutouts: $("opt-cutouts"),
  track: $("opt-track"),
  extrasNote: $("extras-note"),
  density: $("density"),
  estimate: $("estimate"),
  eta: $("eta"),
  filename: $("filename"),
  start: $("start"),
  error: $("error"),
  settingsButton: $("settings-button"),
  settingsDialog: $("settings-dialog"),
  settingsForm: $("settings-form"),
  settingsNote: $("settings-note"),
  apiKey: $("api-key"),
  progressCard: $("progress-card"),
  stageList: $("stage-list"),
  progress: $("progress"),
  statusText: $("status-text"),
  resultCard: $("result-card"),
  resultVideo: $("result-video"),
  download: $("download"),
  cutoutSection: $("cutouts"),
  downloadAll: $("download-all"),
  timeline: $("opt-timeline"),
  cutoutGrid: $("cutout-grid"),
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
    if (key) localStorage.setItem(KEY_STORAGE, key);
    else localStorage.removeItem(KEY_STORAGE);
  } catch {
    /* storage blocked: the key just won't be remembered */
  }
}

// ---- API: fake (in-browser) and real (fetch) share the same calls ----
const fakeApi = {
  // The file to "export" is kept here so the result can play it.
  pendingFile: null,
  jobs: new Map(),

  async createUpload(file) {
    const jobId = "job-" + Math.random().toString(36).slice(2, 8);
    this.pendingFile = file;
    this.jobs.set(jobId, { status: "uploaded", startedAt: 0 });
    return { jobId, uploadUrl: "fake://upload" };
  },
  async upload(_url, file, onProgress) {
    for (let p = 0; p <= 100; p += 10) {
      onProgress(p / 100);
      await sleep(100);
    }
    return file;
  },
  async analyze() {
    await sleep(300);
    return { bpm: null, message: "BPM detection needs the server (test mode)",
             video: { fps: 30, frames: 600, duration: 20, width: 360, height: 640 } };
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
    if (res.status === 401) throw new KeyError("The API key wasn't accepted. Check it in Settings.");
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
      xhr.onerror = () => reject(new Error("Upload failed (network error). Is the server running?"));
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
    if (!res.ok) throw new Error(`Could not start the export (${res.status})`);
    return res.json();
  },
  async getJob(jobId) {
    const res = await fetch(`${API_BASE}/api/v1/jobs/${jobId}`, { headers: this.headers() });
    if (!res.ok) throw new Error(`Status check failed (${res.status})`);
    return res.json();
  },
};

// A rejected API key: handled by opening Settings.
class KeyError extends Error {}

const api = USE_FAKE_API ? fakeApi : realApi;
let currentKey = "";
// The upload of the video picked now: { file, jobId }. Set once it's on the server.
let uploaded = null;
let busy = false;

// ---- Helpers ----
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const hasKey = () => USE_FAKE_API || Boolean(currentKey);

function showError(message) {
  els.error.textContent = message;
  els.error.hidden = !message;
}

function setBusy(value, label = "Working…") {
  busy = value;
  els.start.disabled = value;
  els.video.disabled = value;
  els.dropzone.classList.toggle("busy", value);
  els.start.textContent = value ? label : "Export MP4";
}

function setChip(text, kind = "") {
  els.uploadChip.textContent = text;
  els.uploadChip.className = `chip ${kind}`;
  els.uploadChip.hidden = !text;
}

function setBpmHint(html) {
  els.bpmHint.innerHTML = html;
  els.bpmHint.hidden = !html;
}

function formatSize(bytes) {
  return bytes > 1e6 ? `${(bytes / 1e6).toFixed(1)} MB` : `${Math.max(1, Math.round(bytes / 1e3))} KB`;
}

function escapeHtml(text) {
  return text.replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
}

// Cleans up the typed name: no path characters, and it always ends in .mp4.
function outputName(raw) {
  const base = (raw || "dance-export").trim().replace(/\.mp4$/i, "").replace(/[^A-Za-z0-9 _-]+/g, "").replace(/\s+/g, "-");
  return (base || "dance-export") + ".mp4";
}

// ---- Settings (the API key) ----
function updateKeyIndicator() {
  els.apiKey.placeholder = currentKey ? "Saved in this browser (type to replace)" : "Paste your key";
}

function openSettings(note = "") {
  els.settingsNote.textContent = note;
  els.settingsNote.hidden = !note;
  els.apiKey.value = "";
  updateKeyIndicator();
  els.settingsDialog.showModal();
  els.apiKey.focus();
}

els.settingsButton.addEventListener("click", () => openSettings());
els.settingsDialog.addEventListener("close", () => {
  if (els.settingsDialog.returnValue !== "save") return;
  const typed = els.apiKey.value.trim();
  if (typed) {
    currentKey = typed;
    saveApiKey(typed);
  }
  updateKeyIndicator();
  // A video was waiting for the key: upload it now.
  if (hasKey() && !busy && !uploaded && els.video.files && els.video.files.length > 0) onVideoPicked();
});

// ---- Options and the preview ----
function currentOptions() {
  return {
    skeleton: els.skeleton.checked,
    mask: els.mask.checked,
    // Layout: the dancer alone, side by side with the video, or the video alone.
    layout: els.layoutDancer.checked ? "dancer" : els.layoutVideo.checked ? "video" : "split",
    laneEvery: Number(document.querySelector('input[name="lane-every"]:checked')?.value || 2),
    hold: els.hold.checked,
    cutout: els.cutout.checked,
    cutouts: els.cutouts.checked,
    track: els.track.checked,
    timeline: els.timeline.checked,
  };
}

// The skeleton and tint are drawn on the original video, which the Dancer layout leaves out.
function syncOptions() {
  const opts = currentOptions();
  const original = opts.layout !== "dancer";
  els.skeleton.disabled = !original;
  els.mask.disabled = !original;
  els.extrasNote.hidden = original;
  els.laneOptions.hidden = !opts.timeline;
  if (window.renderPreview) window.renderPreview(opts);
  updateEstimate();
}
for (const input of [els.skeleton, els.mask, els.layoutDancer, els.layoutSplit, els.layoutVideo, els.hold, els.paneMask,
                     els.cutout, els.cutouts, els.track, els.timeline, ...document.querySelectorAll('input[name="lane-every"]')])
  input.addEventListener("change", syncOptions);

// ---- Beat ----
// Poses per beat: More doubles the BPM (a pose on every half beat), Fewer halves it. Counted against
// the song's own BPM: the detected one, or the last one typed in.
let baseBpm = Number(els.bpm.value) || 120;

function updateDensity() {
  const bpm = Number(els.bpm.value);
  const ratio = Number.isFinite(bpm) && baseBpm > 0 ? bpm / baseBpm : 1;
  const nice = (n) => (Math.abs(n - Math.round(n)) < 0.01 ? String(Math.round(n)) : n.toFixed(2));
  if (Math.abs(ratio - 1) < 0.01) els.density.textContent = "1 pose per beat";
  else if (ratio > 1) els.density.textContent = `${nice(ratio)} poses per beat`;
  else els.density.textContent = `1 pose every ${nice(1 / ratio)} beats`;
}

function scaleBpm(factor) {
  const bpm = Number(els.bpm.value);
  if (!Number.isFinite(bpm)) return;
  els.bpm.value = Math.min(400, Math.max(20, bpm * factor)).toFixed(2);
  updateDensity();
  updateEstimate();
}
els.bpmHalf.addEventListener("click", () => scaleBpm(0.5));
els.bpmDouble.addEventListener("click", () => scaleBpm(2));
// A BPM typed in by hand becomes the song's BPM.
els.bpm.addEventListener("input", () => {
  const bpm = Number(els.bpm.value);
  if (Number.isFinite(bpm) && bpm > 0) baseBpm = bpm;
  updateDensity();
  updateEstimate();
});

// ---- Upload and BPM detection ----
// Uploads `file`, then (when `detect` is set) asks for its BPM and fills in the recommendation.
async function uploadVideo(file, detect) {
  setChip("Starting upload…", "working");
  const { jobId, uploadUrl } = await api.createUpload(file);
  await api.upload(uploadUrl, file, (f) => setChip(`Uploading ${Math.round(f * 100)}%`, "working"));
  uploaded = { file, jobId };
  setChip("Uploaded", "ok");
  if (!detect) return;

  setChip("Detecting the BPM…", "working");
  const result = await api.analyze(jobId);
  videoInfo = result.video && result.video.frames ? result.video : null;
  updateEstimate();
  if (result.bpm) {
    els.bpm.value = result.bpm.toFixed(2);
    baseBpm = Number(els.bpm.value);
    updateDensity();
    els.startTime.value = result.firstBeat.toFixed(3);
    const unsure = result.confidence < 0.2 ? " The beat isn't clear, so check it by ear." : "";
    setBpmHint(
      `<strong>Detected ${result.bpm.toFixed(1)} BPM</strong>, first beat at ${result.firstBeat.toFixed(2)} s.${unsure}`
    );
    setChip(`Uploaded · ${result.bpm.toFixed(0)} BPM`, "ok");
  } else {
    setBpmHint(escapeHtml(result.message || "Couldn't find a steady beat: set the BPM yourself."));
  }
}

function showPickedFile(file) {
  els.fileName.textContent = file ? file.name : "";
  els.fileMeta.textContent = file ? `${formatSize(file.size)} · drop another file to replace it` : "";
  if (!file) {
    els.fileName.innerHTML = "Drop a dance video here, or <u>browse</u>";
    els.fileMeta.textContent = "MP4 or MOV. It uploads right away so the BPM can be detected.";
  }
}

// Picking a video: upload it and recommend a BPM right away.
async function onVideoPicked() {
  showError("");
  setBpmHint("");
  setChip("");
  uploaded = null;
  videoInfo = null;
  updateEstimate();
  els.resultCard.hidden = true;
  const file = els.video.files && els.video.files[0];
  showPickedFile(file);
  if (!file) return;
  if (!hasKey()) {
    setChip("Waiting for the API key");
    openSettings("Add your API key to upload the video and detect its BPM.");
    return;
  }

  setBusy(true, "Uploading…");
  try {
    await uploadVideo(file, true);
  } catch (err) {
    setChip("Upload failed");
    if (err instanceof KeyError) openSettings(err.message);
    else showError(err.message || "Something went wrong.");
  } finally {
    setBusy(false);
    updateEstimate();
  }
}
els.video.addEventListener("change", onVideoPicked);

// Drag and drop onto the drop zone.
for (const type of ["dragenter", "dragover"])
  els.dropzone.addEventListener(type, (e) => {
    e.preventDefault();
    if (!busy) els.dropzone.classList.add("dragging");
  });
for (const type of ["dragleave", "drop"])
  els.dropzone.addEventListener(type, () => els.dropzone.classList.remove("dragging"));
els.dropzone.addEventListener("drop", (e) => {
  e.preventDefault();
  if (busy || !e.dataTransfer || e.dataTransfer.files.length === 0) return;
  els.video.files = e.dataTransfer.files;
  els.video.dispatchEvent(new Event("change", { bubbles: true }));
});

// ---- Export progress ----
// The server's stages after Export, in order: what each says (given done/total, when it counts
// something) and how much of the progress bar it takes. Saving cutouts only happens when asked for.
const STAGES = [
  { status: "preparing", name: "Getting the video ready", share: 0.02, say: () => "Getting the video ready…" },
  {
    status: "following-dancer",
    name: "Following the dancer",
    share: 0.33,
    trackOnly: true,
    say: (d, t) => (t ? `Following the dancer (${d} / ${t} frames)…` : "Following the dancer…"),
  },
  {
    status: "finding-poses",
    name: "Finding the dancer's poses",
    share: 0.33,
    beatsOnly: true,
    say: (d, t) => (t ? `Finding the dancer's poses (${d} / ${t} beats)…` : "Finding the dancer's poses…"),
  },
  {
    status: "rendering",
    name: "Rendering the overlays",
    share: 0.5,
    say: (d, t) => (t ? `Rendering frame ${d} / ${t}…` : "Rendering…"),
  },
  { status: "finishing", name: "Adding the audio", share: 0.05, say: () => "Adding the audio and finishing the video…" },
  {
    status: "saving-cutouts",
    name: "Saving dancer cutouts",
    share: 0.1,
    cutoutsOnly: true,
    say: (d, t) => (t ? `Saving dancer cutouts (${d} / ${t})…` : "Saving dancer cutouts…"),
  },
];

// `flags`: { cutouts, track } as sent to the server.
const stagesFor = (flags) =>
  STAGES.filter((s) => (!s.cutoutsOnly || flags.cutouts) && (!s.trackOnly || flags.track) && (!s.beatsOnly || !flags.track));

// Where a job status sits: its stage index (-1 while queued), its label, and the bar position (0..1).
function describeStage(job, flags) {
  const stages = stagesFor(flags);
  const index = stages.findIndex((s) => s.status === job.status);
  if (index < 0) return { index: -1, label: job.status === "queued" ? "Waiting in the queue…" : "Working…", fraction: 0 };
  const totalShare = stages.reduce((sum, s) => sum + s.share, 0);
  const before = stages.slice(0, index).reduce((sum, s) => sum + s.share, 0);
  const stage = stages[index];
  const within = job.total ? Math.min(1, job.done / job.total) : 0;
  return {
    index,
    label: `Step ${index + 1} of ${stages.length}: ${stage.say(job.done, job.total)}`,
    fraction: (before + within * stage.share) / totalShare,
  };
}

function renderStages(flags, activeIndex, allDone = false) {
  els.stageList.replaceChildren(
    ...stagesFor(flags).map((stage, i) => {
      const li = document.createElement("li");
      li.textContent = stage.name;
      if (allDone || i < activeIndex) li.className = "done";
      else if (i === activeIndex) li.className = "active";
      return li;
    })
  );
}

// ---- Export ----
// What's sent to the server to start the export.
function requestOptions() {
  const opts = currentOptions();
  return {
    bpm: Number(els.bpm.value),
    startTime: Number(els.startTime.value),
    // The processed dancer always shows; the split view adds the original video beside it.
    // The server draws the dancer pane when split is set or the video is left out.
    view: { skeleton: opts.skeleton, mask: opts.mask, split: opts.layout !== "video", original: opts.layout !== "dancer",
            holdMask: opts.hold, cutout: opts.cutout, timeline: opts.timeline, laneEvery: opts.laneEvery },
    filename: outputName(els.filename.value),
    cutouts: opts.cutouts,
    track: opts.track,
  };
}

// ---- Processing-time estimate ----
// Seconds per unit of work for each stage, measured on the development machine (an x64 build running
// emulated on ARM, so most servers will be faster). During an export the estimate corrects itself from
// the speed it actually sees, so these only need to be roughly right.
const COST = {
  preparing: () => 0.15,
  findPosesPerBeat: () => 0.08,
  followPerFrame: (px) => 0.006 + 0.045e-6 * px, // pose tracking: grows with the frame size
  renderPerFrame: (px, view) =>
    0.0025 +
    (view.split || !view.original ? (view.cutout ? 0.002e-6 : 0.021e-6) * px : 0) + // the dancer pane: the colored mask costs most
    (view.original && view.mask ? 0.021e-6 * px : 0) + // the tint over the video
    (view.timeline ? 0.0012 : 0), // the pose timeline's lane
  finishingPerSecond: () => 0.015, // adding the audio
  cutoutPerBeat: () => 0.012,
};

let videoInfo = null; // { fps, frames, duration, width, height }, from the BPM check

// Seconds each stage should take for these options: [{ status, seconds }], in order.
function planStages(options) {
  if (!videoInfo) return [];
  const { fps, frames, duration, width, height } = videoInfo;
  const px = width * height;
  const beatSeconds = 60 / options.bpm;
  const first = Math.max(0, options.startTime);
  const beats = first < duration ? Math.floor((duration - first) / beatSeconds) + 1 : 0;
  const spanFrames = beats > 0 ? Math.round((beats - 1) * beatSeconds * fps) + 1 : 0;
  const plan = [{ status: "preparing", seconds: COST.preparing() }];
  if (options.track) plan.push({ status: "following-dancer", seconds: spanFrames * COST.followPerFrame(px) });
  else plan.push({ status: "finding-poses", seconds: beats * COST.findPosesPerBeat() });
  // The timeline's pictograms are made before the first frame: real-dancer ones read each beat's frame.
  const pictograms = options.view.timeline ? beats * (options.view.cutout ? 0.02 : 0.006) : 0;
  plan.push({ status: "rendering", seconds: frames * COST.renderPerFrame(px, options.view) + pictograms });
  plan.push({ status: "finishing", seconds: duration * COST.finishingPerSecond() });
  if (options.cutouts) plan.push({ status: "saving-cutouts", seconds: beats * COST.cutoutPerBeat() });
  return plan;
}

function formatDuration(seconds) {
  const s = Math.max(1, Math.round(seconds));
  if (s < 20) return `${s} s`;
  if (s < 60) return `${Math.round(s / 5) * 5} s`;
  const minutes = Math.floor(s / 60);
  const rest = Math.round((s % 60) / 10) * 10;
  if (rest === 0) return `${minutes} min`;
  if (rest === 60) return `${minutes + 1} min`;
  return `${minutes} min ${rest} s`;
}

// Before exporting: the whole job's estimate, under the Export button.
function updateEstimate() {
  const options = requestOptions();
  const valid = Number.isFinite(options.bpm) && options.bpm > 0 && Number.isFinite(options.startTime);
  const plan = valid ? planStages(options) : [];
  els.estimate.hidden = plan.length === 0 || busy;
  if (els.estimate.hidden) return;
  const total = plan.reduce((sum, stage) => sum + stage.seconds, 0);
  els.estimate.innerHTML = `Estimated processing time: <strong>about ${formatDuration(total)}</strong>`;
}

// During an export: time left, from the speed of the stage running now and how the stages so far
// compared with the plan (that ratio scales the stages still to come).
function makeEtaTracker(plan) {
  let current = null, currentStart = 0, actualSoFar = 0, plannedSoFar = 0, shown = null;
  return function update(job) {
    const now = performance.now() / 1000;
    if (job.status !== current) {
      const finished = plan.find((s) => s.status === current);
      if (finished) {
        actualSoFar += now - currentStart;
        plannedSoFar += finished.seconds;
      }
      current = job.status;
      currentStart = now;
    }
    const index = plan.findIndex((s) => s.status === current);
    if (index < 0) return null;
    const speed = plannedSoFar > 0.5 ? Math.min(4, Math.max(0.25, actualSoFar / plannedSoFar)) : 1;
    const elapsed = now - currentStart;
    let left = Math.max(0, plan[index].seconds * speed - elapsed);
    if (job.total > 0 && job.done > 0 && elapsed > 0.5) left = ((job.total - job.done) * elapsed) / job.done;
    for (const later of plan.slice(index + 1)) left += later.seconds * speed;
    // Ease toward the new figure so it doesn't jump around from one poll to the next.
    shown = shown === null ? left : 0.5 * shown + 0.5 * left;
    return shown;
  };
}

function validate() {
  if (!els.video.files || els.video.files.length === 0) return "Choose a video first.";
  const bpm = Number(els.bpm.value);
  if (!Number.isFinite(bpm) || bpm < 20 || bpm > 400) return "BPM must be between 20 and 400.";
  const start = Number(els.startTime.value);
  if (!Number.isFinite(start) || start < 0) return "The first beat can't be negative.";
  return "";
}

async function runExport(event) {
  event.preventDefault();
  showError("");

  const problem = validate();
  if (problem) return showError(problem);
  if (!hasKey()) return openSettings("Add your API key to export.");

  const file = els.video.files[0];
  const options = requestOptions();
  const stagePlan = planStages(options);

  setBusy(true);
  els.estimate.hidden = true;
  const trackEta = makeEtaTracker(stagePlan);
  els.eta.hidden = true;
  els.resultCard.hidden = true;
  els.progressCard.hidden = false;
  renderStages(options, -1);
  els.progress.value = 0;
  els.statusText.textContent = "Starting…";
  els.progressCard.scrollIntoView({ behavior: "smooth", block: "nearest" });
  try {
    // Usually uploaded when it was picked; if not, upload now without touching the BPM.
    if (!uploaded || uploaded.file !== file) {
      els.statusText.textContent = "Uploading the video…";
      await uploadVideo(file, false);
    }
    await api.startJob(uploaded.jobId, options);

    // Poll until the job finishes or fails. The bar never goes backwards.
    let shown = 0;
    for (;;) {
      const job = await api.getJob(uploaded.jobId);
      if (job.status === "done") {
        renderStages(options, -1, true);
        els.progress.value = 100;
        els.statusText.textContent = "Done";
        els.eta.hidden = true;
        showResult(job, options.filename);
        return;
      }
      if (job.status === "failed") throw new Error(job.error || "The export failed.");
      const { index, label, fraction } = describeStage(job, options);
      shown = Math.max(shown, fraction);
      renderStages(options, index);
      els.progress.value = Math.round(shown * 100);
      els.statusText.textContent = label;
      const left = trackEta(job);
      els.eta.hidden = left === null;
      if (left !== null) els.eta.textContent = left < 1.5 ? "Almost done" : `About ${formatDuration(left)} left`;
      await sleep(POLL_MS);
    }
  } catch (err) {
    els.progressCard.hidden = true;
    if (err instanceof KeyError) openSettings(err.message);
    else showError(err.message || "Something went wrong.");
  } finally {
    setBusy(false);
  }
}

function showResult(job, filename) {
  els.resultVideo.src = job.downloadUrl;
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
  els.downloadAll.hidden = !job.cutoutsZip;
  if (job.cutoutsZip) {
    els.downloadAll.href = job.cutoutsZip;
    els.downloadAll.download = filename.replace(/\.mp4$/i, "") + "-cutouts.zip";
  }
  els.resultCard.hidden = false;
  els.resultCard.scrollIntoView({ behavior: "smooth", block: "nearest" });
}

// ---- Start up ----
currentKey = loadApiKey();
updateKeyIndicator();
if (USE_FAKE_API) setBpmHint("Test mode: no server is used. The export is your own file.");
els.form.addEventListener("submit", runExport);
syncOptions();
