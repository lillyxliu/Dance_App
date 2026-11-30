// Overlay preview: a vector sketch of what the chosen options do, drawn over two frames of the sample
// video (see preview-data.js). Nothing here is rendered by the server; it only shows the idea.
//
//   renderPreview({ skeleton, mask, split, hold, cutout, cutouts })
(function () {
  const D = window.PREVIEW_DATA;
  const NS = "http://www.w3.org/2000/svg";
  const W = D ? D.width : 360;
  const H = D ? D.height : 640;
  const GAP = 18;
  const MIN_VISIBILITY = 0.5;

  // Same colors as the app's overlays.
  const SIDE_COLOR = { L: "#ff9628", R: "#28beff", C: "#ebebeb" };
  const MASK_COLOR = "#ff3cc8";

  // BlazePose's skeleton (MediaPipe POSE_CONNECTIONS): [from, to, side].
  const BONES = [
    [0, 1, "L"], [1, 2, "L"], [2, 3, "L"], [3, 7, "L"], [0, 4, "R"], [4, 5, "R"], [5, 6, "R"], [6, 8, "R"],
    [9, 10, "C"], [11, 12, "C"], [11, 13, "L"], [13, 15, "L"], [15, 17, "L"], [15, 19, "L"], [15, 21, "L"],
    [17, 19, "L"], [12, 14, "R"], [14, 16, "R"], [16, 18, "R"], [16, 20, "R"], [16, 22, "R"], [18, 20, "R"],
    [11, 23, "L"], [12, 24, "R"], [23, 24, "C"], [23, 25, "L"], [25, 27, "L"], [27, 29, "L"], [29, 31, "L"],
    [27, 31, "L"], [24, 26, "R"], [26, 28, "R"], [28, 30, "R"], [30, 32, "R"], [28, 32, "R"],
  ];
  // The big limbs, drawn as soft highlights inside the colored mask to suggest depth.
  const LIMBS = [[11, 13], [13, 15], [12, 14], [14, 16], [23, 25], [25, 27], [24, 26], [26, 28]];
  const jointSide = (i) => (i === 0 ? "C" : i <= 3 ? "L" : i <= 6 ? "R" : i % 2 === 1 ? "L" : "R");

  function el(name, attrs = {}, parent) {
    const node = document.createElementNS(NS, name);
    for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, v);
    if (parent) parent.append(node);
    return node;
  }
  const px = ([x, y]) => [x * W, y * H];
  const outlinePath = (frame) =>
    frame.outline.map((p, i) => `${i ? "L" : "M"}${px(p).map((v) => v.toFixed(1)).join(",")}`).join("") + "Z";

  function drawSkeleton(parent, frame) {
    const g = el("g", { "stroke-linecap": "round" }, parent);
    const visible = (i) => frame.landmarks[i][2] >= MIN_VISIBILITY;
    for (const [a, b, side] of BONES) {
      if (!visible(a) || !visible(b)) continue;
      const [x1, y1] = px(frame.landmarks[a]);
      const [x2, y2] = px(frame.landmarks[b]);
      el("line", { x1, y1, x2, y2, stroke: SIDE_COLOR[side], "stroke-width": 3.4 }, g);
    }
    frame.landmarks.forEach((lm, i) => {
      if (lm[2] < MIN_VISIBILITY) return;
      const [cx, cy] = px(lm);
      el("circle", { cx, cy, r: 3.6, fill: SIDE_COLOR[jointSide(i)], stroke: "rgba(0,0,0,.55)", "stroke-width": 1 }, g);
    });
  }

  // The colored mask: the outline filled with a shaded pink, limbs a little brighter (as if nearer).
  function drawColoredMask(parent, frame, clipId) {
    el("path", { d: outlinePath(frame), fill: "url(#mask-shade)" }, parent);
    const limbs = el("g", { "clip-path": `url(#${clipId})`, stroke: "#ff9be6", "stroke-linecap": "round", opacity: 0.35 }, parent);
    for (const [a, b] of LIMBS) {
      const [x1, y1] = px(frame.landmarks[a]);
      const [x2, y2] = px(frame.landmarks[b]);
      el("line", { x1, y1, x2, y2, "stroke-width": 24 }, limbs);
    }
  }

  // The real dancer: the frame's photo, clipped to the mask outline.
  function drawCutout(parent, frame, clipId) {
    el("image", { href: frame.image, width: W, height: H, "clip-path": `url(#${clipId})`, preserveAspectRatio: "none" }, parent);
  }

  // A small dark pill with white text in the pane's bottom-left corner.
  function label(parent, text, fontSize) {
    const padX = fontSize * 0.6;
    const height = fontSize * 1.55;
    const g = el("g", { transform: `translate(${fontSize * 0.6}, ${H - fontSize * 2.2})` }, parent);
    const pill = el("rect", { height, rx: height / 2, width: text.length * fontSize * 0.58 + padX * 2,
                              fill: "rgba(15,12,24,.72)" }, g);
    const t = el("text", { x: padX, y: fontSize * 1.08, "font-size": fontSize, "font-weight": 600, fill: "#fff",
                           "font-family": "Inter, system-ui, sans-serif" }, g);
    t.textContent = text;
    // Fit the pill to the text once it can be measured (it has to be on the page for that).
    requestAnimationFrame(() => {
      const width = t.getComputedTextLength();
      if (width > 0) pill.setAttribute("width", width + padX * 2);
    });
  }

  function definitions(svg) {
    const defs = el("defs", {}, svg);
    const shade = el("linearGradient", { id: "mask-shade", x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
    el("stop", { offset: "0%", "stop-color": "#ff7ad9" }, shade);
    el("stop", { offset: "100%", "stop-color": "#c21f8f" }, shade);
    for (const key of ["current", "keyframe"]) {
      const clip = el("clipPath", { id: `clip-${key}`, clipPathUnits: "userSpaceOnUse" }, defs);
      el("path", { d: outlinePath(D[key]) }, clip);
    }
    const pane = el("clipPath", { id: "pane-round", clipPathUnits: "userSpaceOnUse" }, defs);
    el("rect", { width: W, height: H, rx: 16 }, pane);
  }

  // A few example cutout files: the dancer on a see-through background, one per beat.
  function drawCutoutStrip(container) {
    container.replaceChildren();
    const tiles = [
      { frame: D.keyframe, flip: false },
      { frame: D.current, flip: false },
      { frame: D.keyframe, flip: true },
    ];
    for (const [i, { frame, flip }] of tiles.entries()) {
      const tile = document.createElement("div");
      tile.className = "tile checker";
      const xs = frame.outline.map((p) => p[0] * W), ys = frame.outline.map((p) => p[1] * H);
      const pad = 10;
      const box = [Math.min(...xs) - pad, Math.min(...ys) - pad, Math.max(...xs) - Math.min(...xs) + 2 * pad,
                   Math.max(...ys) - Math.min(...ys) + 2 * pad];
      const svg = el("svg", { viewBox: box.join(" "), "aria-hidden": "true" }, tile);
      const g = el("g", flip ? { transform: `translate(${2 * box[0] + box[2]},0) scale(-1,1)` } : {}, svg);
      drawCutout(g, frame, frame === D.keyframe ? "clip-keyframe" : "clip-current");
      tile.title = `Example cutout ${i + 1}`;
      container.append(tile);
    }
    const more = document.createElement("div");
    more.className = "tile more";
    more.textContent = "+ one for every beat";
    container.append(more);
  }

  // A dashed "camera" box around the dancer, with corner brackets and a small label.
  function cameraFrame(parent, frame, fontSize) {
    const xs = frame.outline.map((p) => p[0] * W), ys = frame.outline.map((p) => p[1] * H);
    const pad = 18;
    const x = Math.max(6, Math.min(...xs) - pad), y = Math.max(6, Math.min(...ys) - pad);
    const w = Math.min(W - 6, Math.max(...xs) + pad) - x, h = Math.min(H - 6, Math.max(...ys) + pad) - y;
    const g = el("g", { fill: "none", stroke: "#fff", "stroke-linecap": "round" }, parent);
    el("rect", { x, y, width: w, height: h, rx: 10, "stroke-width": 2, "stroke-dasharray": "8 7", opacity: 0.85 }, g);
    const c = 22;
    for (const [cx, cy, dx, dy] of [[x, y, 1, 1], [x + w, y, -1, 1], [x, y + h, 1, -1], [x + w, y + h, -1, -1]])
      el("path", { d: `M${cx},${cy + dy * c} L${cx},${cy} L${cx + dx * c},${cy}`, "stroke-width": 4 }, g);
    const t = el("text", { x: x + w / 2, y: y - 8, "text-anchor": "middle", "font-size": fontSize * 0.8, "font-weight": 600,
                           fill: "#fff", stroke: "rgba(0,0,0,.55)", "stroke-width": 3, "paint-order": "stroke",
                           "font-family": "Inter, system-ui, sans-serif" }, g);
    t.textContent = "camera follows";
    if (y - 8 < fontSize) t.setAttribute("y", y + h + fontSize);
  }

  window.renderPreview = function renderPreview(options) {
    const svg = document.getElementById("preview-svg");
    if (!svg || !D) return;
    svg.replaceChildren();
    // The processed dancer always shows; the split view puts the original video beside it.
    const width = options.split ? 2 * W + GAP : W;
    svg.setAttribute("viewBox", `0 0 ${width} ${H}`);
    definitions(svg);
    const fontSize = options.split ? 22 : 17;

    // Left (split view only): the video, with the tint and skeleton over it.
    if (options.split) {
      const left = el("g", { "clip-path": "url(#pane-round)" }, svg);
      el("image", { href: D.current.image, width: W, height: H, preserveAspectRatio: "none" }, left);
      if (options.mask) el("path", { d: outlinePath(D.current), fill: MASK_COLOR, "fill-opacity": 0.45 }, left);
      if (options.skeleton) drawSkeleton(left, D.current);
      label(left, "Video", fontSize);
    }

    // The dancer alone, from this frame or (holding) from the last beat.
    const pane = el("g", { transform: `translate(${options.split ? W + GAP : 0}, 0)` }, svg);
    const inner = el("g", { "clip-path": "url(#pane-round)" }, pane);
    el("rect", { width: W, height: H, fill: "#000" }, inner);
    const key = options.hold ? "keyframe" : "current";
    if (options.cutout) drawCutout(inner, D[key], `clip-${key}`);
    else drawColoredMask(inner, D[key], `clip-${key}`);
    const what = options.cutout ? "Cutout" : "Mask";
    label(inner, options.hold ? `${what} · held` : what, fontSize);

    // Following the dancer: a camera frame around them, which moves and zooms to keep them centered.
    if (options.track) cameraFrame(options.split ? el("g", {}, svg) : inner, D.current, fontSize);

    const cutoutStrip = document.getElementById("cutout-strip");
    cutoutStrip.hidden = !options.cutouts;
    if (!cutoutStrip.hidden) drawCutoutStrip(cutoutStrip);
  };
})();
