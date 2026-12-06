"use strict";

const video = document.querySelector("#display");
const surface = document.querySelector("#screen");
const status = document.querySelector("#status");
const connect = document.querySelector("#connect");
const fullscreen = document.querySelector("#fullscreen");
const disconnect = document.querySelector("#disconnect");
const token = location.hash.slice(1);
const webApp = document.documentElement.hasAttribute("data-sidepanel-web");
const autoConnectPauseKey = "sidepanel-auto-connect-paused";
let peer;
let startupTimer;
let offerID;
let touchChannel;
const contacts = new Map();
let gesture = "tap";
let scrollDistance = 0;

function releaseSession() {
  const id = offerID;
  offerID = null;
  if (id) void post("/release", { id }, true).catch(() => {});
}

window.addEventListener("pagehide", releaseSession);

function disconnected(message) {
  releaseSession();
  clearTimeout(startupTimer);
  endTouch();
  touchChannel = null;
  document.body.classList.remove("touch-ready");
  const oldPeer = peer;
  peer = null;
  oldPeer?.close();
  if (document.fullscreenElement === surface) {
    document.exitFullscreen().catch(() => {});
  } else if (document.webkitFullscreenElement === surface) {
    document.webkitExitFullscreen();
  }
  video.srcObject = null;
  document.body.classList.remove("playing");
  status.textContent = message;
  connect.disabled = false;
}

async function post(path, body, keepalive = false) {
  const response = await fetch(path, {
    method: "POST",
    headers: webApp ? { "Content-Type": "application/json" }
      : { Authorization: "Bearer " + token, "Content-Type": "application/json" },
    body: body ? JSON.stringify(body) : undefined,
    keepalive,
    signal: AbortSignal.timeout(8000),
  });
  if (!response.ok) throw new Error(await response.text());
  return response;
}

function gatherCandidates(connection) {
  return new Promise((resolve) => {
    if (connection.iceGatheringState === "complete") {
      resolve();
      return;
    }
    const timeout = setTimeout(finished, 2500);
    function finished() {
      clearTimeout(timeout);
      connection.removeEventListener("icegatheringstatechange", changed);
      resolve();
    }
    function changed() {
      if (connection.iceGatheringState === "complete") finished();
    }
    connection.addEventListener("icegatheringstatechange", changed);
  });
}

async function startConnection() {
  if (peer) return;
  connect.disabled = true;
  status.textContent = "Connecting…";
  let connection;
  try {
    connection = new RTCPeerConnection({ iceServers: [] });
    peer = connection;
    startupTimer = setTimeout(() => {
      disconnected("No video arrived. Check the network connection and try again.");
    }, 14000);
    connection.ondatachannel = ({ channel }) => {
      if (peer !== connection || channel.label !== "sidepanel-touch") return;
      touchChannel = channel;
      function updateTouchAvailability() {
        if (touchChannel !== channel) return;
        const ready = channel.readyState === "open";
        if (!ready) endTouch();
        document.body.classList.toggle("touch-ready", ready);
      }
      channel.addEventListener("open", updateTouchAvailability);
      channel.addEventListener("close", updateTouchAvailability);
      updateTouchAvailability();
    };
    connection.ontrack = ({ track }) => {
      if (peer !== connection) return;
      video.srcObject = new MediaStream([track]);
      video.play().catch(() => {
        if (peer === connection) {
          needsTap = true;
          connect.hidden = false;
          disconnected("Playback was blocked. Tap Connect to try again.");
        }
      });
    };
    connection.onconnectionstatechange = () => {
      if (peer !== connection) return;
      if (["failed", "closed"].includes(connection.connectionState)) {
        disconnected("The display disconnected. Try connecting again.");
      }
    };

    const { id, type, sdp } = await (await post("/offer")).json();
    if (peer !== connection) {
      void post("/release", { id }, true).catch(() => {});
      return;
    }
    offerID = id;
    await connection.setRemoteDescription({ type, sdp });
    await connection.setLocalDescription(await connection.createAnswer());
    await gatherCandidates(connection);
    if (peer !== connection) return;
    await post("/answer", { id, sdp: connection.localDescription.sdp });
  } catch (error) {
    if (!connection || peer === connection) disconnected(error.message || "Could not connect.");
  }
}

let needsTap = false;
let automaticPaused = false;
let pauseRequestPending = false;
if (webApp) {
  try { automaticPaused = localStorage.getItem(autoConnectPauseKey) === "1"; } catch {}
}

function pauseAutomaticConnection(paused) {
  automaticPaused = paused;
  if (webApp) {
    try {
      if (paused) localStorage.setItem(autoConnectPauseKey, "1");
      else localStorage.removeItem(autoConnectPauseKey);
    } catch {}
  }
}

async function saveWebPause(paused) {
  pauseRequestPending = true;
  connect.disabled = true;
  try {
    await post("/api/pause", { paused }, true);
    return true;
  } catch {
    status.textContent = paused ? "Disconnected. Could not save the pause on Omarchy."
      : "Could not resume. Check the USB connection and tap Connect.";
    return false;
  } finally {
    pauseRequestPending = false;
    connect.disabled = false;
  }
}

connect.addEventListener("click", async () => {
  if (pauseRequestPending) return;
  if (webApp && automaticPaused && !(await saveWebPause(false))) return;
  needsTap = false;
  pauseAutomaticConnection(false);
  startConnection();
});
// A Home Screen app can briefly have cached markup while fetching the updated script.
disconnect?.addEventListener("click", () => {
  if (pauseRequestPending) return;
  pauseAutomaticConnection(true);
  disconnected("Disconnected. Tap Connect to resume.");
  connect.hidden = false;
  if (webApp) void saveWebPause(true);
});

function sendTouch(kind, point = { x: 0, y: 0 }, steps = 0) {
  if (touchChannel?.readyState !== "open") return;
  if (kind === "move" && touchChannel.bufferedAmount > 1024) return;
  touchChannel.send(JSON.stringify([kind, point.x, point.y, steps]));
}

function touchPoint(event, clampToImage = false) {
  const rect = video.getBoundingClientRect();
  const scale = Math.min(rect.width / video.videoWidth, rect.height / video.videoHeight);
  const width = scale * video.videoWidth;
  const height = scale * video.videoHeight;
  if (!width || !height) return null;

  // Ignore letterboxing when a finger lands and clamp drags at the display edge.
  const x = (event.clientX - rect.x - (rect.width - width) / 2) / width;
  const y = (event.clientY - rect.y - (rect.height - height) / 2) / height;
  if (!clampToImage && (x < 0 || x >= 1 || y < 0 || y >= 1)) return null;
  const coordinate = (value) => Math.min(65535, Math.max(0, Math.floor(value * 65536)));
  return { x: coordinate(x), y: coordinate(y), clientX: event.clientX, clientY: event.clientY };
}

function endTouch() {
  if (gesture === "drag") sendTouch("cancel");
  contacts.clear();
  gesture = "tap";
  scrollDistance = 0;
}

video.addEventListener("pointerdown", (event) => {
  if (event.pointerType !== "touch" || touchChannel?.readyState !== "open" ||
      !document.body.classList.contains("playing") || contacts.size >= 2) return;
  const point = touchPoint(event);
  if (!point) return;
  event.preventDefault();
  video.setPointerCapture(event.pointerId);
  if (contacts.size === 1) {
    if (gesture === "drag") sendTouch("cancel");
    gesture = "scroll";
    scrollDistance = 0;
  }
  contacts.set(event.pointerId, point);
});

video.addEventListener("pointermove", (event) => {
  const previous = contacts.get(event.pointerId);
  if (!previous) return;
  const point = touchPoint(event, true);
  if (!point) return;
  if (gesture === "tap") {
    if (Math.hypot(point.clientX - previous.clientX, point.clientY - previous.clientY) < 8) return;
    sendTouch("down", previous);
    gesture = "drag";
  }
  contacts.set(event.pointerId, point);
  if (gesture === "drag") {
    sendTouch("move", point);
  } else if (contacts.size === 2) {
    scrollDistance += (previous.clientY - point.clientY) / 2;
    const steps = Math.max(-8, Math.min(8, Math.trunc(scrollDistance / 24)));
    if (steps) {
      scrollDistance -= steps * 24;
      const [first, second] = contacts.values();
      sendTouch("scroll", { x: Math.floor((first.x + second.x) / 2),
                            y: Math.floor((first.y + second.y) / 2) }, steps);
    }
  }
});

video.addEventListener("pointerup", (event) => {
  const previous = contacts.get(event.pointerId);
  if (!previous) return;
  const point = touchPoint(event, true) ?? previous;
  contacts.delete(event.pointerId);
  if (gesture === "tap") sendTouch("down", point);
  if (gesture !== "scroll") sendTouch("up", point);
  if (!contacts.size) {
    gesture = "tap";
    scrollDistance = 0;
  }
});

for (const type of ["pointercancel", "lostpointercapture"]) {
  video.addEventListener(type, (event) => {
    if (contacts.has(event.pointerId)) endTouch();
  });
}
video.addEventListener("contextmenu", (event) => {
  if (touchChannel?.readyState === "open") event.preventDefault();
});
document.addEventListener("visibilitychange", () => {
  if (document.hidden) endTouch();
});

function updateFullscreenButton() {
  fullscreen.hidden = !(document.fullscreenEnabled || document.webkitFullscreenEnabled ||
                         video.webkitSupportsFullscreen);
}

fullscreen.addEventListener("click", async () => {
  try {
    if (document.fullscreenElement === surface) {
      await document.exitFullscreen();
    } else if (document.webkitFullscreenElement === surface) {
      document.webkitExitFullscreen();
    } else if (document.fullscreenEnabled && surface.requestFullscreen) {
      await surface.requestFullscreen();
    } else if (document.webkitFullscreenEnabled && surface.webkitRequestFullscreen) {
      surface.webkitRequestFullscreen();
    } else if (video.webkitSupportsFullscreen && video.webkitEnterFullscreen) {
      video.webkitEnterFullscreen();
    }
  } catch {
    fullscreen.textContent = "Retry full screen";
  }
});

video.addEventListener("loadedmetadata", updateFullscreenButton);
function fullscreenChanged() {
  endTouch();
  fullscreen.textContent = document.fullscreenElement === surface || document.webkitFullscreenElement === surface
    ? "Exit full screen" : "Full screen";
}
document.addEventListener("fullscreenchange", fullscreenChanged);
document.addEventListener("webkitfullscreenchange", fullscreenChanged);

video.addEventListener("playing", () => {
  if (!peer) return;
  clearTimeout(startupTimer);
  updateFullscreenButton();
  document.body.classList.add("playing");
});

window.addEventListener("pagehide", () => disconnected("Connect to your second display."));

if (!window.RTCPeerConnection) {
  status.textContent = "This browser cannot receive a WebRTC display.";
  connect.hidden = true;
} else if (webApp) {
  const pairing = document.querySelector("#pairing");
  let pairingMessage = "";
  let pairingPending = false;
  let refreshPending = false;

  async function refresh() {
    if (document.hidden || refreshPending || pairingPending || pauseRequestPending) return;
    refreshPending = true;
    try {
      const response = await fetch("/api/status", { signal: AbortSignal.timeout(3500) });
      if (!response.ok) throw new Error();
      const { paired, active, paused } = await response.json();
      if (pauseRequestPending) return;
      if (paired && paused && !peer) pauseAutomaticConnection(true);
      pairing.hidden = paired || !active;
      connect.hidden = !paired || !active || !(needsTap || automaticPaused);
      if (!active || !paired) {
        disconnected(!active ? "Waiting for display. Start Sidepanel from the USB quick tray."
          : pairingMessage || "Enter the setup code shown by Sidepanel on Omarchy.");
      } else if (automaticPaused) {
        status.textContent = "Disconnected. Tap Connect to resume.";
      } else if (!needsTap && !peer) {
        void startConnection();
      }
    } catch {
      if (!peer) status.textContent = "Waiting for Sidepanel on USB.";
    } finally {
      refreshPending = false;
    }
  }

  pairing.addEventListener("submit", async (event) => {
    event.preventDefault();
    if (pairingPending) return;
    pairingPending = true;
    const button = pairing.querySelector("button");
    button.disabled = true;
    try {
      const response = await fetch("/api/pair", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ code: pairing.elements.code.value }), signal: AbortSignal.timeout(6000),
      });
      if (response.ok) {
        pairing.reset();
        pairing.hidden = true;
        pairingMessage = "";
        pauseAutomaticConnection(false);
        void startConnection();
      } else {
        pairingMessage = response.status === 429 ? "Restart the display for a fresh setup code."
          : response.status === 503 ? "Waiting for display." : "Check the setup code and try again.";
      }
    } catch {
      pairingMessage = "Could not reach Sidepanel. Try pairing again.";
    } finally {
      pairingPending = false;
      button.disabled = false;
      if (pairingMessage) status.textContent = pairingMessage;
    }
  });

  window.addEventListener("pageshow", refresh);
  document.addEventListener("visibilitychange", refresh);
  setInterval(refresh, 2500);
  void refresh();
  navigator.serviceWorker?.register("/worker.js").catch(() => {});
} else if (!/^[a-f0-9]{64}$/.test(token)) {
  status.textContent = "Scan the QR code shown in Sidepanel on your computer.";
  connect.hidden = true;
}
