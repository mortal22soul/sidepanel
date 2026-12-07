import assert from "node:assert/strict";
import { spawn, execFileSync } from "node:child_process";
import { once } from "node:events";
import { createConnection } from "node:net";
import { createHash, X509Certificate } from "node:crypto";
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

async function hostControl(action, options = {}) {
  const socket = createConnection(join(process.env.XDG_RUNTIME_DIR, "sidepanel-host.sock"));
  try {
    await once(socket, "connect");
    const lines = createInterface({ input: socket });
    socket.write(JSON.stringify({ action, ...options }) + "\n");
    const [line] = await once(lines, "line");
    return JSON.parse(line);
  } finally {
    socket.destroy();
  }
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

const args = process.argv.slice(2);
const touch = args.includes("--touch");
const pwa = args.includes("--pwa");
const address = args.find((argument) => !argument.startsWith("--")) ?? "127.0.0.1";
const baseOutputs = new Set(monitors().map(({ name }) => name));
const profile = await mkdtemp(join(tmpdir(), "sidepanel-test-"));
const env = { ...process.env, XDG_CONFIG_HOME: profile, XDG_DATA_HOME: profile };
const sidepanel = spawn("./build/sidepanel",
  pwa ? ["--host"] : ["--listen", address, ...(touch ? ["--touch"] : [])], {
    env, stdio: ["ignore", "pipe", "inherit"],
  });
let gateway;
const gatewayArguments = ["web/server.py", "--address", address, "--port", "48182"];
let browser;
let devtools;
try {
  let url;
  let setupCode;
  let certificatePin;
  if (pwa) {
    await until(() => hostControl("status"), "Persistent host did not start");
    const state = await hostControl("start", { address, touch });
    assert.ok(state.ok);
    url = new URL(state.url);
    setupCode = state.code;
    gateway = spawn("python3", gatewayArguments, { env, stdio: "inherit" });
    const certPath = join(profile, "sidepanel-web", "server.crt");
    const key = new X509Certificate(await until(() => readFile(certPath), "Web certificate was not created"))
      .publicKey.export({ type: "spki", format: "der" });
    certificatePin = createHash("sha256").update(key).digest("base64");
  } else {
    url = await streamUrl(sidepanel);
  }
  const added = monitors().filter(({ name }) => !baseOutputs.has(name));
  assert.equal(added.length, 1);
  assert.equal(added[0].mirrorOf, "none");
  assert.deepEqual([added[0].width, added[0].height], [1280, 960]);
  const request = { method: "POST", signal: AbortSignal.timeout(3000) };
  assert.equal((await fetch(new URL("/offer", url), request)).status, 401);
  assert.equal(url.port, "48080", "The pairing page must use the firewall's fixed port");
  if (!pwa) {
    const offer = await fetch(new URL("/offer", url), {
      ...request,
      headers: { Authorization: "Bearer " + url.hash.slice(1) },
    });
    assert.equal(offer.status, 200);
    const { sdp } = await offer.json();
    assert.equal(/^m=application /m.test(sdp), touch);
    const candidates = sdp.split(/\r?\n/).filter((line) => line.startsWith("a=candidate:"));
    assert.ok(candidates.length > 0, "The offer must advertise a reachable ICE candidate");
    for (const candidate of candidates) {
      const [, , protocol, , , port] = candidate.split(" ");
      assert.equal(protocol.toLowerCase(), "udp");
      assert.equal(port, url.port, "WebRTC must use the same numeric port as the pairing page");
    }

  }
  const viewerURL = pwa ? "https://" + address + ":48182/" : url.href;
  browser = spawn("chromium", [
    "--headless", "--no-first-run", "--disable-background-networking",
    "--remote-debugging-port=0", "--user-data-dir=" + join(profile, "chromium"),
    ...(certificatePin ? ["--ignore-certificate-errors-spki-list=" + certificatePin] : []), "about:blank",
  ], { stdio: "ignore" });

  const devtoolsPort = await until(async () => {
    const file = await readFile(join(profile, "chromium", "DevToolsActivePort"), "utf8");
    return Number(file.split("\n")[0]);
  }, "Chromium did not start");
  const tabs = await (await fetch("http://127.0.0.1:" + devtoolsPort + "/json/list")).json();
  devtools = await connectDevTools(tabs.find(({ type }) => type === "page").webSocketDebuggerUrl);
  await devtools.send("Page.navigate", { url: viewerURL });

  async function evaluate(expression) {
    const response = await devtools.send("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true });
    if (response.exceptionDetails) throw new Error(response.exceptionDetails.text);
    return response.result.value;
  }

  async function play() {
    if (pwa && setupCode) {
      await until(() => evaluate(`(() => {
        const pairing = document.querySelector("#pairing");
        if (!pairing || pairing.hidden) return false;
        document.querySelector("#code").value = ${JSON.stringify(setupCode)};
        pairing.requestSubmit();
        return true;
      })()`), "Web viewer did not offer pairing");
      setupCode = null;
    }
    if (!pwa) await until(() => evaluate(`document.readyState === "complete" && Boolean(document.querySelector("#connect")) &&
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
  const outputName = added[0].name;
  const changeRefresh = `hl.monitor({output='${outputName}',mode='1280x960@30',position='auto-right',scale=1})`;
  assert.equal(execFileSync("hyprctl", ["eval", changeRefresh], { encoding: "utf8" }).trim(), "ok");
  await until(() => monitors().some(({ name, refreshRate }) => name === outputName && Math.abs(refreshRate - 30) < 1),
    "The virtual output did not survive a refresh-rate change", 4000);
  await until(() => evaluate(`document.body.classList.contains("playing") &&
    document.querySelector("video").getVideoPlaybackQuality().totalVideoFrames >= ${initial.frames + 18}`),
  "The viewer stopped receiving video after the refresh-rate change", 4000);
  console.log("Video kept playing on the same virtual output after a refresh-rate change.");
  assert.notEqual(await evaluate('getComputedStyle(document.querySelector("#fullscreen")).display'), "none");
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
  await until(() => evaluate('document.fullscreenElement?.id === "screen"'), "The video did not enter full screen");
  assert.ok(await evaluate('document.fullscreenElement.contains(document.querySelector("#disconnect"))'));
  const fullscreenSize = await evaluate(`(() => {
    const video = document.querySelector("video");
    return [video.clientWidth, video.clientHeight, innerWidth, innerHeight];
  })()`);
  assert.deepEqual(fullscreenSize.slice(0, 2), fullscreenSize.slice(2));
  if (touch) {
    await until(() => evaluate('document.body.classList.contains("touch-ready")'), "The touch channel did not connect");
    const bounds = await evaluate(`(() => {
      const video = document.querySelector("video");
      const { x, y, width, height } = video.getBoundingClientRect();
      const fit = Math.min(width / video.videoWidth, height / video.videoHeight);
      const displayWidth = fit * video.videoWidth;
      const displayHeight = fit * video.videoHeight;
      return { x: x + (width - displayWidth) / 2, y: y + (height - displayHeight) / 2,
               width: displayWidth, height: displayHeight };
    })()`);
    function touchPoint(x, y, id = 0) {
      return { x: Math.round(bounds.x + bounds.width * x), y: Math.round(bounds.y + bounds.height * y), id };
    }
    async function touchInput(type, ...touchPoints) {
      await devtools.send("Input.dispatchTouchEvent", { type, touchPoints });
      // Chromium can coalesce moves injected within the same rendered frame.
      await delay(90);
    }
    async function cursorArrives(x, y, message) {
      const output = monitors().find(({ name }) => name === added[0].name);
      const expected = [output.x + output.width * x, output.y + output.height * y];
      let cursor;
      try {
        await until(() => {
          cursor = execFileSync("hyprctl", ["cursorpos"], { encoding: "utf8" }).trim()
            .split(",").map(Number);
          return cursor.every((coordinate, axis) => Math.abs(coordinate - expected[axis]) < 6);
        }, message, 4000);
      } catch (error) {
        throw new Error(`${message}. Expected cursor ${expected}, got ${cursor}.`, { cause: error });
      }
    }
    const positions = pwa ? ["left", "right", "above", "below"] : [null];
    for (const position of positions) {
      if (position) {
        const currentOutput = () => monitors().find(({ name }) => name === added[0].name);
        const previous = currentOutput();
        assert.ok((await hostControl("placement", { position })).ok);
        await until(() => {
          const { x, y } = currentOutput();
          return x !== previous.x || y !== previous.y;
        }, `Virtual monitor did not move ${position}`);
      }
      const location = position ? ` with placement set to ${position}` : " on the virtual output";
      for (const x of [0.05, 0.95]) {
        await touchInput("touchStart", touchPoint(x, 0.94));
        await touchInput("touchEnd");
        await cursorArrives(x, 0.94, `An edge tap missed${location}`);
      }

      await touchInput("touchStart", touchPoint(0.25, 0.25));
      await touchInput("touchMove", touchPoint(0.45, 0.40));
      await touchInput("touchMove", touchPoint(0.60, 0.55));
      await cursorArrives(0.60, 0.55, `A full-screen drag missed${location}`);
      await touchInput("touchEnd");

      await touchInput("touchStart", touchPoint(0.35, 0.7), touchPoint(0.65, 0.7, 1));
      await touchInput("touchMove", touchPoint(0.35, 0.5), touchPoint(0.65, 0.5, 1));
      await touchInput("touchMove", touchPoint(0.35, 0.3), touchPoint(0.65, 0.3, 1));
      await cursorArrives(0.50, 0.30, `A two-finger swipe missed${location}`);
      await touchInput("touchEnd");
      console.log(`Full-screen taps, drag, and two-finger scroll reached the expected coordinates${location}.`);
    }
  }

  await evaluate('void document.exitFullscreen()');
  await until(() => evaluate('document.fullscreenElement === null'), "The video did not exit full screen");
  console.log("The video entered and exited full screen.");

  await devtools.send("Page.navigate", { url: "about:blank" });
  await until(() => evaluate('location.href === "about:blank"'), "Viewer did not close");
  await devtools.send("Page.navigate", { url: viewerURL });
  const reopened = await play();
  assert.deepEqual([reopened.width, reopened.height], [1280, 960]);
  console.log("Chromium decoded 1280 × 960 frames on the initial connection and after reconnecting.");

  await evaluate('document.querySelector("#disconnect").click()');
  await until(() => evaluate('!document.body.classList.contains("playing")'), "Disconnect did not stop playback");
  if (pwa) {
    await until(() => evaluate('!document.querySelector("#connect").disabled'), "The pause request did not finish");
    await evaluate('localStorage.removeItem("sidepanel-auto-connect-paused")');
    await devtools.send("Page.navigate", { url: "about:blank" });
    await until(() => evaluate('location.href === "about:blank"'), "The paused viewer did not close");
    gateway.kill();
    await once(gateway, "exit");
    gateway = spawn("python3", gatewayArguments, { env, stdio: "inherit" });
    await until(async () => {
      const socket = createConnection({ host: address, port: Number(new URL(viewerURL).port) });
      try {
        await once(socket, "connect");
        return true;
      } finally {
        socket.destroy();
      }
    }, "The HTTPS gateway did not restart");
    await devtools.send("Page.navigate", { url: viewerURL });
    await until(() => evaluate(`document.querySelector("#status")?.textContent === "Disconnected. Tap Connect to resume."
      && !document.querySelector("#connect").hidden`), "The Home Screen viewer did not retain its paused state");
    assert.equal(await evaluate(`fetch("/api/pause", {
      method: "POST", credentials: "omit", body: JSON.stringify({ paused: false }),
    }).then(response => response.status)`), 401);
    assert.equal(await evaluate('fetch("/offer", { method: "POST" }).then(response => response.status)'), 409);
    await evaluate('document.querySelector("#connect").click()');
    const resumed = await play();
    assert.deepEqual([resumed.width, resumed.height], [1280, 960]);

    const children = await readFile(`/proc/${sidepanel.pid}/task/${sidepanel.pid}/children`, "utf8");
    let encoder;
    for (const child of children.match(/\d+/g) ?? []) {
      try {
        if ((await readFile(`/proc/${child}/comm`, "utf8")).trim() === "ffmpeg") {
          encoder = Number(child);
          break;
        }
      } catch (error) {
        if (error.code !== "ENOENT") throw error;
      }
    }
    assert.ok(encoder, "Could not find the test host's FFmpeg process");
    process.kill(encoder, "SIGSTOP");
    const failure = await until(async () => {
      const state = await hostControl("status");
      return state.state === "failed" && state;
    }, "The host did not report the stalled encoder", 12_000);
    assert.match(failure.status, /No encoded frames arrived/);
    assert.deepEqual(new Set(monitors().map(({ name }) => name)), baseOutputs);
    assert.throws(() => process.kill(encoder, 0), { code: "ESRCH" });

    assert.ok((await hostControl("start", { address, touch })).ok);
    await devtools.send("Page.navigate", { url: viewerURL });
    const recovered = await play();
    assert.deepEqual([recovered.width, recovered.height], [1280, 960]);
    console.log("A stalled encoder released the output, and the paired viewer recovered after restarting the display.");
  }
} finally {
  devtools?.close();
  if (browser && browser.exitCode === null && browser.signalCode === null) {
    browser.kill();
    await once(browser, "exit");
  }
  if (gateway && gateway.exitCode === null && gateway.signalCode === null) {
    gateway.kill();
    await once(gateway, "exit");
  }
  if (sidepanel.exitCode === null && sidepanel.signalCode === null) {
    sidepanel.kill();
    await once(sidepanel, "exit");
  }
  await rm(profile, { recursive: true, force: true, maxRetries: 4 });
  assert.deepEqual(new Set(monitors().map(({ name }) => name)), baseOutputs);
}
console.log("Unauthenticated pairing was rejected and the virtual display was removed on exit.");
