import assert from "node:assert/strict";
import { spawn, execFileSync } from "node:child_process";
import { once } from "node:events";
import { createInterface } from "node:readline";
import { mkdtemp, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { setTimeout as delay } from "node:timers/promises";

async function until(action, message, timeout = 18_000) {
  const end = Date.now() + timeout;
  let lastError;
  do {
    try {
      const result = await action();
      if (result) return result;
    } catch (error) {
      lastError = error;
    }
    await delay(100);
  } while (Date.now() < end);
  throw new Error(message, { cause: lastError });
}

function monitors() {
  return JSON.parse(execFileSync("hyprctl", ["-j", "monitors"], { encoding: "utf8" }));
}

function streamUrl(child) {
  const lines = createInterface({ input: child.stdout });
  return new Promise((resolve, reject) => {
    const timeout = setTimeout(() => reject(new Error("Timed out starting Sidepanel")), 6000);
    lines.once("line", (line) => {
      clearTimeout(timeout);
      resolve(new URL(line));
    });
    lines.once("close", () => {
      clearTimeout(timeout);
      reject(new Error("Sidepanel exited without a pairing URL"));
    });
  });
}

async function connectDevTools(endpoint) {
  const socket = new WebSocket(endpoint);
  await once(socket, "open");
  let counter = 0;
  const commands = new Map();
  socket.addEventListener("message", ({ data }) => {
    const { id, result, error } = JSON.parse(data);
    const callbacks = commands.get(id);
    if (!callbacks) return;
    commands.delete(id);
    if (error) callbacks.reject(new Error(error.message));
    else callbacks.resolve(result);
  });
  return {
    close: () => socket.close(),
    send(method, params = {}) {
      const id = ++counter;
      return new Promise((resolve, reject) => {
        commands.set(id, { resolve, reject });
        socket.send(JSON.stringify({ id, method, params }));
      });
    },
  };
}

const address = process.argv[2] ?? "127.0.0.1";
const baseOutputs = new Set(monitors().map(({ name }) => name));
const profile = await mkdtemp(join(tmpdir(), "sidepanel-test-"));
const sidepanel = spawn("./build/sidepanel", ["--listen", address], { stdio: ["ignore", "pipe", "inherit"] });
let browser;
let devtools;
try {
  const url = await streamUrl(sidepanel);
  const added = monitors().filter(({ name }) => !baseOutputs.has(name));
  assert.equal(added.length, 1);
  assert.equal(added[0].mirrorOf, "none");
  assert.deepEqual([added[0].width, added[0].height], [1280, 960]);
  const request = { method: "POST", signal: AbortSignal.timeout(3000) };
  assert.equal((await fetch(new URL("/offer", url), request)).status, 401);
  assert.equal(url.port, "48080", "The pairing page must use the firewall's fixed port");
  const offer = await fetch(new URL("/offer", url), {
    ...request,
    headers: { Authorization: "Bearer " + url.hash.slice(1) },
  });
  assert.equal(offer.status, 200);
  const candidates = (await offer.json()).sdp.split(/\r?\n/).filter((line) => line.startsWith("a=candidate:"));
  assert.ok(candidates.length > 0, "The offer must advertise a reachable ICE candidate");
  for (const candidate of candidates) {
    const [, , protocol, , , port] = candidate.split(" ");
    assert.equal(protocol.toLowerCase(), "udp");
    assert.equal(port, url.port, "WebRTC must use the same numeric port as the pairing page");
  }

  browser = spawn("chromium", [
    "--headless", "--no-first-run", "--disable-background-networking",
    "--remote-debugging-port=0", "--user-data-dir=" + profile, "about:blank",
  ], { stdio: "ignore" });

  const devtoolsPort = await until(async () => {
    const file = await readFile(join(profile, "DevToolsActivePort"), "utf8");
    return Number(file.split("\n")[0]);
  }, "Chromium did not start");
  const tabs = await (await fetch("http://127.0.0.1:" + devtoolsPort + "/json/list")).json();
  devtools = await connectDevTools(tabs.find(({ type }) => type === "page").webSocketDebuggerUrl);
  await devtools.send("Page.navigate", { url: url.href });

  async function evaluate(expression) {
    const response = await devtools.send("Runtime.evaluate", { expression, returnByValue: true });
    if (response.exceptionDetails) throw new Error(response.exceptionDetails.text);
    return response.result.value;
  }

  async function play() {
    await until(() => evaluate(`document.readyState === "complete" && Boolean(document.querySelector("#connect")) &&
      (document.querySelector("#connect").click(), true)`), "Viewer did not load");
    try {
      return await until(() => evaluate(`(() => {
        const video = document.querySelector("video");
        const frames = video.getVideoPlaybackQuality().totalVideoFrames;
        if (!document.body.classList.contains("playing") || frames < 12) return null;
        return { width: video.videoWidth, height: video.videoHeight, frames };
      })()`), "WebRTC receiver did not decode frames");
    } catch (error) {
      const status = await evaluate('document.querySelector("#status")?.textContent');
      throw new Error(`${error.message}. Viewer status: ${status}`, { cause: error });
    }
  }

  const initial = await play();
  assert.deepEqual([initial.width, initial.height], [1280, 960]);
  assert.equal(await evaluate('getComputedStyle(document.querySelector("#fullscreen")).display'), "block");
  const fullscreenButton = await evaluate(`(() => {
    const { x, y, width, height } = document.querySelector("#fullscreen").getBoundingClientRect();
    return { x: x + width / 2, y: y + height / 2 };
  })()`);
  await devtools.send("Input.dispatchMouseEvent", {
    ...fullscreenButton, type: "mousePressed", button: "left", clickCount: 1,
  });
  await devtools.send("Input.dispatchMouseEvent", {
    ...fullscreenButton, type: "mouseReleased", button: "left", clickCount: 1,
  });
  await until(() => evaluate('document.fullscreenElement?.id === "display"'), "The video did not enter full screen");
  const fullscreenSize = await evaluate(`(() => {
    const video = document.fullscreenElement;
    return [video.clientWidth, video.clientHeight, innerWidth, innerHeight];
  })()`);
  assert.deepEqual(fullscreenSize.slice(0, 2), fullscreenSize.slice(2));
  await evaluate('void document.exitFullscreen()');
  await until(() => evaluate('document.fullscreenElement === null'), "The video did not exit full screen");
  console.log("The video entered and exited full screen.");

  await devtools.send("Page.navigate", { url: "about:blank" });
  await until(() => evaluate('location.href === "about:blank"'), "Viewer did not close");
  await devtools.send("Page.navigate", { url: url.href });
  const reopened = await play();
  assert.deepEqual([reopened.width, reopened.height], [1280, 960]);
  console.log("Chromium decoded 1280 × 960 frames on the initial connection and after reconnecting.");
} finally {
  devtools?.close();
  if (browser && browser.exitCode === null && browser.signalCode === null) {
    browser.kill();
    await once(browser, "exit");
  }
  if (sidepanel.exitCode === null && sidepanel.signalCode === null) {
    sidepanel.kill();
    await once(sidepanel, "exit");
  }
  await rm(profile, { recursive: true, force: true, maxRetries: 4 });
  assert.deepEqual(new Set(monitors().map(({ name }) => name)), baseOutputs);
}
console.log("Unauthenticated pairing was rejected and the virtual display was removed on exit.");
