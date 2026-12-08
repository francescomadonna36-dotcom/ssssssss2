
"use strict";
const bridge = window.chrome && window.chrome.webview;
const send = message => { if (bridge) bridge.postMessage(message); };
const $ = id => document.getElementById(id);
const all = (selector, root) => Array.prototype.slice.call((root || document).querySelectorAll(selector));

if (!bridge) document.body.dataset.preview = "1";

/* Pages. */
const tabs = all("#rail [data-tab]");
function activate(tab, focus) {
  for (const candidate of tabs) {
    const active = candidate === tab;
    candidate.setAttribute("aria-selected", String(active));
    candidate.tabIndex = active ? 0 : -1;
    const page = $(candidate.dataset.tab);
    if (page) page.hidden = !active;
  }
  $("pages").scrollTop = 0;
  if (focus) tab.focus();
}
for (const tab of tabs) {
  tab.addEventListener("click", () => activate(tab));
}
$("rail").addEventListener("keydown", event => {
  const index = tabs.indexOf(document.activeElement);
  if (index < 0) return;
  let next = -1;
  if (event.key === "ArrowDown" || event.key === "ArrowRight") next = (index + 1) % tabs.length;
  else if (event.key === "ArrowUp" || event.key === "ArrowLeft") next = (index - 1 + tabs.length) % tabs.length;
  else if (event.key === "Home") next = 0;
  else if (event.key === "End") next = tabs.length - 1;
  if (next >= 0) { event.preventDefault(); activate(tabs[next], true); }
});

/* Controls. */
const controls = all("[data-key]");
function syncChamOptions() {
  $("cham-ignore-visible-row").hidden = !document.querySelector('[data-key="cham_on"]').checked;
}

function paintRange(input) {
  const min = Number(input.min), max = Number(input.max), value = Number(input.value);
  const percent = max > min ? ((value - min) / (max - min)) * 100 : 0;
  input.style.setProperty("--pct", percent.toFixed(2) + "%");
  const output = input.parentElement.querySelector("output");
  if (!output) return;
  const unit = input.dataset.unit || "";
  output.textContent = (unit === " m" && value === 0) ? "Unlimited" : value + unit;
}

function wire(input) {
  if (input.type === "range") paintRange(input);
  const eventName = input.type === "range" ? "input" : "change";
  input.addEventListener(eventName, () => {
    if (input.type === "range") paintRange(input);
    if (input.dataset.key === "cham_on") syncChamOptions();
    const raw = input.type === "checkbox" ? (input.checked ? 1 : 0)
                                         : Math.round(Number(input.value) * Number(input.dataset.scale || 1));
    send("set:" + input.dataset.key + ":" + raw);
  });
}
controls.forEach(wire);
syncChamOptions();

/* Colors. */
const swatches = all("[data-color]");
function paintSwatch(input, hex) {
  input.value = hex;
  const meta = input.parentElement.querySelector(".hex");
  if (meta) meta.textContent = hex.toUpperCase();
  for (const dot of all('[data-legend-color="' + input.dataset.color + '"]'))
    dot.style.setProperty("--c", hex);
}
for (const input of swatches) {
  input.addEventListener("input", () => {
    const hex = input.value;
    const pairs = hex.slice(1).match(/../g) || ["00", "00", "00"];
    const rgb = pairs.map(pair => parseInt(pair, 16));
    paintSwatch(input, hex);
    send("col:" + input.dataset.color + ":" + rgb.join(","));
  });
}

/* Key bind. */
const keyNames = {
  1: "LMB", 2: "RMB", 4: "MMB", 5: "Mouse 4", 6: "Mouse 5", 9: "Tab",
  16: "Shift", 17: "Ctrl", 18: "Alt", 20: "Caps Lock", 32: "Space",
  13: "Enter", 27: "Esc", 192: "`", 189: "-", 187: "="
};
let aimKey = 0x12, binding = false;
let saKey = 0x06, saBinding = false;

function keyName(value) {
  if (value >= 112 && value <= 123) return "F" + (value - 111);
  if (value >= 48 && value <= 90) return String.fromCharCode(value);
  return keyNames[value] || "VK " + value;
}
function paintKey() {
  const button = $("bind");
  button.textContent = binding ? "Press a key" : keyName(aimKey);
  button.classList.toggle("arm", binding);
}
function paintSaKey() {
  const button = $("sabind");
  button.textContent = saBinding ? "Press a key" : keyName(saKey);
  button.classList.toggle("arm", saBinding);
}
function chooseKey(key) {
  if (saBinding) {
    saKey = key;
    saBinding = false;
    paintSaKey();
    send("set:sa_key:" + key);
    return;
  }
  aimKey = key;
  binding = false;
  paintKey();
  send("set:aa_key:" + key);
}
$("bind").addEventListener("click", () => { binding = !binding; saBinding = false; paintKey(); paintSaKey(); });
$("sabind").addEventListener("click", () => { saBinding = !saBinding; binding = false; paintKey(); paintSaKey(); });

window.addEventListener("keydown", event => {
  if (!binding && !saBinding) return;
  event.preventDefault();
  event.stopPropagation();
  if (event.key === "Escape") { binding = false; saBinding = false; paintKey(); paintSaKey(); }
  else if (event.keyCode) chooseKey(event.keyCode);
}, true);

window.addEventListener("mousedown", event => {
  if (!binding && !saBinding) return;
  const key = [1, 4, 2, 5, 6][event.button];
  if (key) { event.preventDefault(); chooseKey(key); }
}, true);

/* Actions. */
$("close").addEventListener("click", () => send("close:"));

/* Drag/move. */
const head = $("head");
let drag = null;
head.addEventListener("pointerdown", event => {
  if (event.target.closest("button, input, select")) return;
  drag = [event.screenX, event.screenY];
  head.classList.add("dragging");
  head.setPointerCapture(event.pointerId);
});
head.addEventListener("pointermove", event => {
  if (!drag) return;
  send("drag:" + [event.screenX, event.screenY,
                  event.screenX - drag[0], event.screenY - drag[1]].join(","));
});
function endDrag() {
  if (drag) send("dragend:");
  drag = null;
  head.classList.remove("dragging");
}
head.addEventListener("pointerup", endDrag);
head.addEventListener("pointercancel", endDrag);

/* Toast. */
let toastTimer = 0;
function toast(text) {
  const box = $("toast");
  box.textContent = text;
  box.classList.add("up");
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => box.classList.remove("up"), 2400);
}

/* State. */
function applyState(config) {
  for (const input of controls) {
    const value = config[input.dataset.key];
    if (value === undefined || value === null) continue;
    if (input.type === "checkbox") input.checked = Boolean(value);
    else input.value = value / Number(input.dataset.scale || 1);
    if (input.type === "range") paintRange(input);
  }
  syncChamOptions();
  if (config.colors) {
    for (const input of swatches) {
      const rgb = config.colors[input.dataset.color];
      if (!rgb) continue;
      const hex = "#" + rgb.map(v => v.toString(16).padStart(2, "0")).join("");
      paintSwatch(input, hex);
    }
  }
  if (typeof config.aa_key === "number") { aimKey = config.aa_key; paintKey(); }
  if (typeof config.sa_key === "number") { saKey = config.sa_key; paintSaKey(); }
}

function applyTelem(state) {
  $("overlay-fps").textContent = "Overlay FPS: " + Number(state.overlay_fps || 0) +
    " | 1 ms frame request (successful presents, not game FPS)";
  $("reader-status").textContent = "Reader: " + (state.reader_status || "Waiting") +
    (state.startup_ms ? " | Init: " + state.startup_ms + "ms (" + (state.startup_fast ? "direct" : "heap fallback") + ")" : "");
  const capture = [state.capture_menu, state.capture_overlay];
  $("capture-status").textContent = capture.some(value => value === -1)
    ? "Capture exclusion: Failed / unsupported - do not assume your stream is private"
    : capture.every(value => value === 1)
      ? "Capture exclusion: Windows affinity verified (test your Discord stream)"
      : capture.some(value => value === 1)
        ? "Capture exclusion: Applying to both windows..."
        : "Capture exclusion: Off";
  const lives = Boolean(state.pid);
  const targets = Number(state.targets || 0);
  const pill = $("pill");
  pill.dataset.live = lives ? "1" : "0";
  pill.querySelector("em").textContent = lives
    ? (targets === 0 ? "Game found - waiting for player data" : targets === 1 ? "1 player" : targets + " players")
    : "No game process";
  $("fdot").dataset.live = lives ? "1" : "0";
  $("game").textContent = lives ? "Game found (PID " + state.pid + ")" : "Waiting for game process";
  $("los").textContent = ["Off", "Loading", "Ready"][state.los] || "Off";
  $("los").dataset.bad = state.los === 1 ? "1" : "0";
  const revealState = Number(state.reveal_state || 0);
  const revealFields = Number(state.reveal_fields || 0);
  const revealSkipped = Number(state.reveal_skipped || 0);
  $("reveal-status").textContent = "Inventory reveal patch: " +
    (revealState === 2 ? "Active (" + revealFields + " timers)"
     : revealState === 1 ? "Searching for descriptions"
     : revealState === 3 ? "Not found in this scene"
     : "Off") +
    (revealSkipped ? " | skipped " + revealSkipped : "");
  const saState = Number(state.sa_state || 0);
  const weaponLabel = value => ["Off", "Data writes verified (effect unconfirmed)", "Model unavailable", "Read/write refused", "Visual only - shot spread model unavailable", "Paused - menu open", "Paused - game not focused", "Paused - invalid scene/player data", "Paused - stale snapshot"][Number(value || 0)] || "Unknown";
  const recoilLabel = value => ({
    0:"Off", 5:"Paused - menu open", 6:"Paused - game not focused",
    7:"Paused - invalid scene/player data", 8:"Paused - stale snapshot",
    9:"Waiting for left + right mouse buttons",
    10:"Mouse input issued (effect unverified)", 11:"SendInput failed"
  })[Number(value || 0)] || "Unknown";
  $("recoil-status").textContent = "Recoil: " + recoilLabel(state.recoil_state);
  $("spread-status").textContent = "Spread: " + weaponLabel(state.spread_state);
  const saWrites = Number(state.sa_writes || 0);
  $("sa-status").textContent = "Silent aim: " +
    (saState === 1 ? "Aiming (" + saWrites + " writes)"
     : saState === 2 ? "Held - no target"
     : saState === 3 ? "Write refused by the driver"
     : saState === 4 ? "Target found - look model not resolved"
     : "Off");
}

bridge && bridge.addEventListener("message", event => {
  const data = String(event.data || "");
  const cut = data.indexOf(":");
  const kind = cut < 0 ? data : data.slice(0, cut);
  const payload = cut < 0 ? "" : data.slice(cut + 1);
  if (kind === "toast") { toast(payload); return; }
  if (kind === "state") {
    try { applyState(JSON.parse(payload)); } catch (error) { toast("Bad state payload"); }
    return;
  }
  if (kind === "telem") {
    try { applyTelem(JSON.parse(payload)); } catch (error) { /* ignore malformed telemetry */ }
  }
});

/* Escape closes the menu, unless a key capture is in progress. */
window.addEventListener("keydown", event => {
  if (binding || event.key !== "Escape") return;
  send("close:");
});

paintKey();
send("hello:");

/* Deep link: menu.html#aim opens that page. Harmless in the overlay, useful
   when the page is opened in a browser for layout work. */
const linked = tabs.find(tab => "#" + tab.dataset.tab === location.hash);
if (linked) {
  activate(linked);
  /* The browser also scrolls the fragment into view; undo it so the page
     header is not clipped under the top edge. */
  requestAnimationFrame(() => { $("pages").scrollTop = 0; });
}
window.addEventListener("hashchange", () => {
  const target = tabs.find(tab => "#" + tab.dataset.tab === location.hash);
  if (target) activate(target);
});
