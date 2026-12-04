"use strict";

const video = document.querySelector("#display");
const status = document.querySelector("#status");
const connect = document.querySelector("#connect");
const fullscreen = document.querySelector("#fullscreen");
const token = location.hash.slice(1);
let peer;
let startupTimer;

function disconnected(message) {
  clearTimeout(startupTimer);
  const oldPeer = peer;
  peer = null;
  oldPeer?.close();
  video.srcObject = null;
  document.body.classList.remove("playing");
  status.textContent = message;
  connect.disabled = false;
}

async function post(path, body) {
  const response = await fetch(path, {
    method: "POST",
    headers: { Authorization: "Bearer " + token, "Content-Type": "application/json" },
    body: body ? JSON.stringify(body) : undefined,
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

connect.addEventListener("click", async () => {
  connect.disabled = true;
  status.textContent = "Connecting…";
  let connection;
  try {
    connection = new RTCPeerConnection({ iceServers: [] });
    peer = connection;
    startupTimer = setTimeout(() => {
      disconnected("No video arrived. Check the network connection and try again.");
    }, 14000);
    connection.ontrack = ({ track }) => {
      if (peer !== connection) return;
      video.srcObject = new MediaStream([track]);
      video.play().catch(() => {
        if (peer === connection) disconnected("Playback was blocked. Tap Connect to try again.");
      });
    };
    connection.onconnectionstatechange = () => {
      if (peer !== connection) return;
      if (["failed", "closed"].includes(connection.connectionState)) {
        disconnected("The display disconnected. Try connecting again.");
      }
    };

    const { id, type, sdp } = await (await post("/offer")).json();
    if (peer !== connection) return;
    await connection.setRemoteDescription({ type, sdp });
    await connection.setLocalDescription(await connection.createAnswer());
    await gatherCandidates(connection);
    if (peer !== connection) return;
    await post("/answer", { id, sdp: connection.localDescription.sdp });
  } catch (error) {
    if (!connection || peer === connection) disconnected(error.message || "Could not connect.");
  }
});

function updateFullscreenButton() {
  fullscreen.hidden = !(document.fullscreenEnabled || document.webkitFullscreenEnabled ||
                         video.webkitSupportsFullscreen);
}

fullscreen.addEventListener("click", async () => {
  try {
    if (document.fullscreenEnabled && video.requestFullscreen) {
      await video.requestFullscreen();
    } else if (document.webkitFullscreenEnabled && video.webkitRequestFullscreen) {
      video.webkitRequestFullscreen();
    } else if (video.webkitSupportsFullscreen && video.webkitEnterFullscreen) {
      video.webkitEnterFullscreen();
    }
    fullscreen.textContent = "Full screen";
  } catch {
    fullscreen.textContent = "Retry full screen";
  }
});

video.addEventListener("loadedmetadata", updateFullscreenButton);

video.addEventListener("playing", () => {
  if (!peer) return;
  clearTimeout(startupTimer);
  updateFullscreenButton();
  document.body.classList.add("playing");
});

window.addEventListener("pagehide", () => disconnected("Connect to your second display."));

if (!/^[a-f0-9]{64}$/.test(token)) {
  status.textContent = "Scan the QR code shown in Sidepanel on your computer.";
  connect.hidden = true;
} else if (!window.RTCPeerConnection) {
  status.textContent = "This browser cannot receive a WebRTC display.";
  connect.hidden = true;
}
