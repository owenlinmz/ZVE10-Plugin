"use strict";

const get = id => document.getElementById(id);
const canvas = get("preview");
const screen = canvas.getContext("2d", {alpha: false});
const overlay = document.createElement("canvas");
const overlayContext = overlay.getContext("2d");
const descriptions = {
    P: "程序自动", A: "光圈优先", S: "快门优先", M: "手动曝光",
    AUTO: "智能自动", 1: "记忆档 1", 2: "记忆档 2", 3: "记忆档 3",
};
const phases = ["待机", "候选档", "应用中", "已生效", "未生效"];
const categoryLabels = {still: "照片", movie: "视频", sq: "S&Q"};
const events = [];
const held = new Map();
const state = {phase: 0, movie: 0, active: "P", candidate: "?", detents: 0, size: 0};
let available = false;
let sampling = false;
let sampleTimer;
let cue = null;
let cueUntil = 0;
let audio;
let recorder;
let recordingAt = 0;
let downloadUrl;

function isMovie() {
    return state.category ? state.category !== "still" : Boolean(state.movie);
}

function describeState() {
    if (!state.category) return descriptions[state.active] || "未知档位";
    const exposure = descriptions[state.exposure] || "曝光档未知";
    const profile = state.pp > 0 ? `PP${state.pp}` : "PP 关闭";
    return state.switching ? "切换拍摄类别中" : `${exposure} · ${profile}`;
}

function updateText(id, label) {
    const element = get(id);
    if (element.textContent !== label) element.textContent = label;
}

function roundedBox(x, y, width, height, radius, color) {
    screen.fillStyle = color;
    screen.beginPath();
    screen.roundRect(x, y, width, height, radius);
    screen.fill();
}

function text(label, x, y, size, weight, color, align = "left") {
    screen.font = `${weight} ${size}px "Segoe UI", "Microsoft YaHei", sans-serif`;
    screen.fillStyle = color;
    screen.textAlign = align;
    screen.textBaseline = "middle";
    screen.fillText(label, x, y);
}

function paint() {
    const {width, height} = canvas;
    screen.fillStyle = "#243840";
    screen.fillRect(0, 0, width, height);

    if (state.size) {
        const size = state.size * width / 640;
        screen.drawImage(overlay, (width - size) / 2, (height - size) / 2, size, size);
    }

    const modeWidth = state.active === "AUTO" ? 79 : 48;
    roundedBox(26, 25, modeWidth + 77, 45, 7, "#101918d9");
    roundedBox(31, 30, modeWidth, 35, 5, "#a2e3cd");
    text(state.active, 31 + modeWidth / 2, 47, 21, 800, "#14211d", "center");
    text(categoryLabels[state.category] || (isMovie() ? "视频" : "照片"),
         43 + modeWidth, 47, 15, 650, "#f2f5ed");
    roundedBox(width - 130, 29, 104, 35, 7, "#101918bd");
    text("模拟取景", width - 78, 47, 15, 630, "#e7efe8", "center");

    let hud = "";
    let tone = "#e9efe9";
    const actions = [...new Set(held.values())];
    if (actions.length) {
        const lever = actions.at(-1) === "h" ? "中央键" : actions.at(-1) === "w" ? "‹  W" : "T  ›";
        hud = state.phase === 1 ? `${lever}     ${state.candidate}` : lever;
        tone = "#ffda9e";
    } else if (state.phase) {
        hud = `${phases[state.phase]}   ${state.candidate}`;
        tone = state.phase === 3 ? "#9fe9b2" : "#ffda9e";
    } else if (performance.now() < cueUntil) {
        hud = cue;
    }
    if (hud) {
        roundedBox(width / 2 - 111, height - 67, 222, 42, 8, "#121a1adb");
        text(hud, width / 2, height - 46, 18, 700, tone, "center");
    }

    if (recordingAt) {
        const seconds = Math.floor((performance.now() - recordingAt) / 1000);
        const duration = `${String(Math.floor(seconds / 60)).padStart(2, "0")}:${String(seconds % 60).padStart(2, "0")}`;
        updateText("record-status", `录屏中 ${duration}`);
    }
    requestAnimationFrame(paint);
}

function importOverlay(pixels, size) {
    if (overlay.width !== size) {
        overlay.width = size;
        overlay.height = size;
    }
    const rgba = new Uint8ClampedArray(pixels.length);
    for (let i = 0; i < pixels.length; i += 4) {
        rgba[i] = pixels[i + 2];
        rgba[i + 1] = pixels[i + 1];
        rgba[i + 2] = pixels[i];
        rgba[i + 3] = pixels[i + 3];
    }
    overlayContext.putImageData(new ImageData(rgba, size, size), 0, 0);
}

async function sample() {
    if (sampling) return;
    sampling = true;
    clearTimeout(sampleTimer);
    try {
        const now = clock();
        const batch = events.splice(0);
        const levers = [...held.values()];
        batch.push([now, levers.includes("w") ? "w" : "W"],
                   [now, levers.includes("t") ? "t" : "T"]);
        const response = await fetch("/api/frame", {
            method: "POST",
            headers: {"Content-Type": "application/json"},
            body: JSON.stringify({now, events: batch}),
        });
        if (!response.ok) throw new Error(`LVGL HTTP ${response.status}`);
        const next = JSON.parse(response.headers.get("X-Dial-State"));
        const pixels = new Uint8Array(await response.arrayBuffer());
        if (next.size) importOverlay(pixels, next.size);
        if (next.detents > state.detents) clickDetent();
        Object.assign(state, next);
        available = true;
        updateText("active-mode", state.active);
        updateText("mode-description", describeState());
        updateText("status", state.phase ? `${phases[state.phase]} · ${state.candidate}` : "待机");
        get("still").setAttribute("aria-pressed", String(!isMovie()));
        get("movie").setAttribute("aria-pressed", String(state.category ? state.category === "movie" : isMovie()));
        get("reverse").setAttribute("aria-pressed", String(Boolean(state.reverse)));
        for (const key of ["w", "t"]) {
            const dir = (key === "w") !== Boolean(state.reverse) ? "逆时针" : "顺时针";
            get(key).querySelector("span").textContent = dir;
            get(key).setAttribute("aria-label", "按住 " + key.toUpperCase() + "，" + dir + "转动");
        }
        get("wheel-left").disabled = get("wheel-right").disabled = !state.wheel;
        get("sq").hidden = !state.category;
        get("sq").setAttribute("aria-pressed", String(state.category === "sq"));
    } catch {
        available = false;
        updateText("status", "模拟器连接中断，正在重连");
    } finally {
        sampling = false;
        sampleTimer = setTimeout(sample, events.length ? 0 : state.phase || held.size ? 27 : 105);
    }
}

function clock() {
    return Math.floor(performance.timeOrigin + performance.now());
}

function queue(action) {
    events.push([clock(), action]);
    void sample();
}

function press(source, lever) {
    if (held.has(source)) return;
    const alreadyHeld = [...held.values()].includes(lever);
    held.set(source, lever);
    get(lever).classList.add("held");
    startAudio();
    if (!alreadyHeld) queue(lever);
}

function release(source) {
    const lever = held.get(source);
    if (!lever) return;
    held.delete(source);
    if ([...held.values()].includes(lever)) return;
    get(lever).classList.remove("held");
    queue(lever.toUpperCase());
}

function releaseAll() {
    for (const source of held.keys()) release(source);
}

function flash(label) {
    cue = label;
    cueUntil = performance.now() + 650;
}

function confirm() {
    queue("c");
}

function cancel() {
    releaseAll();
    queue("x");
    flash("已取消");
}

for (const button of document.querySelectorAll("[data-lever]")) {
    const lever = button.dataset.lever;
    button.addEventListener("pointerdown", event => {
        if (event.button !== 0) return;
        event.preventDefault();
        button.setPointerCapture(event.pointerId);
        press(`pointer-${event.pointerId}`, lever);
    });
    for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) {
        button.addEventListener(type, event => release(`pointer-${event.pointerId}`));
    }
    button.addEventListener("click", event => {
        if (event.detail === 0) {
            press("accessible", lever);
            release("accessible");
        }
    });
}

const bindings = {KeyW: "w", ArrowLeft: "w", KeyT: "t", ArrowRight: "t"};
window.addEventListener("keydown", event => {
    if (event.altKey || event.metaKey || event.ctrlKey) return;
    const lever = bindings[event.code];
    if (state.wheel && (event.code === "ArrowLeft" || event.code === "ArrowRight")) {
        event.preventDefault();
        if (!event.repeat) queue(event.code === "ArrowLeft" ? "[" : "]");
    } else if (lever) {
        event.preventDefault();
        if (!event.repeat) press(event.code, lever);
    } else if (event.code === "Enter" && (event.target.tagName !== "BUTTON" || event.target.id === "h")) {
        event.preventDefault();
        if (!event.repeat) press(event.code, "h");
    } else if (event.code === "Escape" && !event.repeat) {
        event.preventDefault();
        cancel();
    }
});
window.addEventListener("keyup", event => {
    if (bindings[event.code] || held.has(event.code)) {
        event.preventDefault();
        release(event.code);
    }
});
window.addEventListener("blur", releaseAll);
document.addEventListener("visibilitychange", () => {
    if (document.hidden) releaseAll();
});
get("still").addEventListener("click", () => {
    if (isMovie()) { releaseAll(); queue("p"); }
});
get("movie").addEventListener("click", () => {
    if (state.category ? state.category !== "movie" : !isMovie()) { releaseAll(); queue("v"); }
});
get("sq").addEventListener("click", () => {
    if (state.category && state.category !== "sq") { releaseAll(); queue("q"); }
});
get("reverse").addEventListener("click", () => queue("i"));
get("wheel-left").addEventListener("click", () => queue("["));
get("wheel-right").addEventListener("click", () => queue("]"));
get("confirm").addEventListener("click", confirm);
get("cancel").addEventListener("click", cancel);

function startAudio() {
    if (!window.AudioContext) return;
    if (!audio) {
        const context = new AudioContext();
        const output = context.createGain();
        output.gain.value = 0.24;
        const recording = context.createMediaStreamDestination();
        output.connect(context.destination);
        output.connect(recording);
        const click = context.createBuffer(1, Math.floor(context.sampleRate * 0.022), context.sampleRate);
        const data = click.getChannelData(0);
        for (let i = 0; i < data.length; i++) {
            const body = Math.sin(i * 2 * Math.PI * 960 / context.sampleRate);
            data[i] = (0.55 * body + 0.45 * (Math.random() * 2 - 1)) * Math.exp(-i / (data.length * 0.16));
        }
        audio = {context, output, recording, click};
    }
    if (audio.context.state === "suspended") void audio.context.resume().catch(() => {});
}

function clickDetent() {
    if (!audio || audio.context.state !== "running") return;
    const source = audio.context.createBufferSource();
    source.buffer = audio.click;
    source.connect(audio.output);
    source.start();
}

get("record").addEventListener("click", () => {
    const button = get("record");
    if (recorder && recorder.state === "recording") {
        recorder.stop();
        return;
    }
    if (!available || !canvas.captureStream || !window.MediaRecorder) {
        updateText("record-status", "当前环境无法录屏");
        return;
    }
    if (recorder) return;
    startAudio();
    const stream = canvas.captureStream(30);
    for (const track of audio?.recording.stream.getAudioTracks() ?? []) stream.addTrack(track.clone());
    const mimeType = ["video/webm;codecs=vp8,opus", "video/webm", "video/mp4"]
        .find(type => MediaRecorder.isTypeSupported(type));
    try {
        recorder = new MediaRecorder(stream, mimeType ? {mimeType, videoBitsPerSecond: 6000000} : {});
        const parts = [];
        recorder.addEventListener("dataavailable", event => {
            if (event.data.size) parts.push(event.data);
        });
        const finish = failed => {
            const type = recorder.mimeType.split(";", 1)[0];
            for (const track of stream.getTracks()) track.stop();
            recorder = null;
            recordingAt = 0;
            button.classList.remove("is-recording");
            button.querySelector("span").textContent = "开始录屏";
            if (failed || !parts.length) {
                updateText("record-status", "本次录屏未保存");
                return;
            }
            if (downloadUrl) URL.revokeObjectURL(downloadUrl);
            downloadUrl = URL.createObjectURL(new Blob(parts, {type}));
            const link = get("download");
            link.href = downloadUrl;
            link.download = `ZV-E10-拨轮录屏.${type.startsWith("video/mp4") ? "mp4" : "webm"}`;
            link.hidden = false;
            updateText("record-status", "录屏已就绪");
        };
        let failed = false;
        recorder.addEventListener("error", () => { failed = true; });
        recorder.addEventListener("stop", () => finish(failed), {once: true});
        recorder.start(250);
        recordingAt = performance.now();
        button.classList.add("is-recording");
        button.querySelector("span").textContent = "停止录屏";
    } catch {
        recorder = null;
        for (const track of stream.getTracks()) track.stop();
        updateText("record-status", "浏览器无法开始录屏");
    }
});

requestAnimationFrame(paint);
void sample();
