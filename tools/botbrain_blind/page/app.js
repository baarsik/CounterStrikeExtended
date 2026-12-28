"use strict";

const SIDES = ["A", "B"];
const REASONS = [["aim", "Aim"], ["looking", "Looking around"], ["movement", "Movement"], ["fighting", "Fighting"],
    ["decisions", "Decisions"]];
const CHOICES = {A2: "A much more", A1: "A a little more", "0": "No difference", B1: "B a little more",
    B2: "B much more", skip: "Skipped"};
const NEEDED = 8;              // seconds of each clip before an answer
const START = 0.5;             // playing from before this second counts as a start of the clip
const ASK_TIME = 8000;         // ms that "good or bad?" stays on screen
const RETRY = 2000;            // ms between attempts to save, or to load a clip while the server is away
const GIVE_WAY = 300;          // ms for another tab to save and stop before this one reads the answers
const DRIFT = 0.25;            // s that one clip may be ahead while both play
const MINUTES = 2;             // what a pair took the first person, looking twice and writing notes

const $ = (id) => document.getElementById(id);
const other = (side) => (side === "A" ? "B" : "A");
const show = (element, on) => { element.hidden = !on; };

let pairs = [];
let stops = [];                // after how many pairs a block is complete: good places to stop
let resting = -1;              // the pair that waits behind the screen between two blocks
let saved = {};                // pair number -> newest record
let index = -1;                // pair on screen
let record = null;             // its record, saved as a whole after every change
let clips = null;              // {A: {video, ...}, B: {...}} of the pair on screen
let preloaded = {};            // clip id -> promise of an object URL
let mode = null;               // "A", "B", "turn" or "both" while something plays or is paused in the middle
let usual = "turn";            // what the space bar starts
let active = null;             // the clip being watched; null while both play
let latest = null;             // what was started last on this pair, for replaying it
let token = 0;                 // a newer start makes older ones give up
let paused = [];               // clips to go on with after a pause
let marking = null;            // the mark that is being asked about
let askTimer = 0;
let shownAt = 0;
let visibleSince = 0;          // for counting only the time the page can be seen
let visibleBefore = 0;
let away = false;              // the server did not answer when a clip was asked for

/* ---------- saving ---------- */

const waiting = new Map();
let sending = false;
let failing = false;

function save() {
    if (!record) {
        return;
    }
    count();
    record.rev += 1;
    const copy = JSON.parse(JSON.stringify(record));
    saved[copy.pair] = copy;
    waiting.set(copy.pair, copy);
    send();
}

async function send() {
    if (sending) {
        return;
    }
    sending = true;
    while (waiting.size) {
        const [pair, body] = waiting.entries().next().value;
        let answer = null;
        try {
            answer = await fetch("/api/save", {method: "POST", headers: {"Content-Type": "application/json"},
                body: JSON.stringify(body)});
        } catch (error) {
            answer = null;
        }
        if (answer && answer.ok) {
            failing = false;
            if (waiting.get(pair) === body) {
                waiting.delete(pair);
            }
        } else {
            failing = true;
            status();
            await new Promise((resolve) => setTimeout(resolve, RETRY));
        }
    }
    sending = false;
    status();
}

function status() {
    const element = $("status");
    element.classList.toggle("warn", failing || away);
    if (!failing && away) {
        element.textContent = "The test's server does not answer. Trying again; keep this page open.";
    } else if (failing) {
        element.textContent = "Not saved yet: the test's server does not answer. Trying again; keep this page open.";
    } else if (index >= 0 && record && record.choice !== null) {
        element.textContent = waiting.size ? "Saving" : "Answer saved";
    } else {
        element.textContent = "";
    }
}

/* Reading time and frames into the record. */
function count() {
    const now = performance.now();
    if (visibleSince) {
        visibleBefore += now - visibleSince;
        visibleSince = now;
    }
    record.seconds = visibleBefore / 1000;
    record.at = Date.now();        // with chosen_at, tells which of two tabs was used last
    for (const side of SIDES) {
        const video = clips && clips[side].video;
        if (video && video.getVideoPlaybackQuality) {
            const quality = video.getVideoPlaybackQuality();
            record.frames[side] = clips[side].framesBefore + quality.totalVideoFrames;
            record.dropped[side] = clips[side].droppedBefore + quality.droppedVideoFrames;
        }
    }
}

function event(what, ...rest) {
    if (record) {
        record.events.push([Math.round(performance.now() - shownAt), what, ...rest]);
        if (record.events.length > 600) {
            record.events.shift();
        }
    }
}

/* ---------- clips ---------- */

function load(id) {
    if (!preloaded[id]) {
        const promise = fetchClip(id, () => preloaded[id] === promise);
        preloaded[id] = promise;
        promise.catch(() => {
            if (preloaded[id] === promise) {
                delete preloaded[id];
            }
        });
    }
    return preloaded[id];
}

/* Goes on asking while the server is away; gives up only when it says that there is no such clip. */
async function fetchClip(id, wanted) {
    for (;;) {
        let refused = false;
        try {
            const answer = await fetch(`/clip/${id}.mp4`);
            setAway(false);
            refused = !answer.ok;
            if (answer.ok) {
                return URL.createObjectURL(await answer.blob());
            }
        } catch (error) {
            setAway(true);
        }
        if (refused) {
            throw new Error("no clip");
        }
        await new Promise((resolve) => setTimeout(resolve, RETRY));
        if (!wanted()) {
            throw new Error("let go");
        }
    }
}

function setAway(now) {
    if (away !== now) {
        away = now;
        status();
    }
}

/* Keeps the clips of this pair and the next in memory and lets go of the others. */
function tidy() {
    const keep = new Set();
    for (const pair of pairs.slice(Math.max(0, index), index + 2)) {
        keep.add(pair.a);
        keep.add(pair.b);
    }
    for (const id of Object.keys(preloaded)) {
        if (!keep.has(id)) {
            preloaded[id].then((url) => URL.revokeObjectURL(url), () => {});
            delete preloaded[id];
        }
    }
}

function figure(side) {
    return document.querySelector(`.clip[data-side="${side}"]`);
}

function setUpClip(side, id, pairIndex) {
    const box = figure(side);
    const screen = box.querySelector(".screen");
    const video = document.createElement("video");
    video.muted = true;
    video.playsInline = true;
    video.preload = "auto";
    video.disablePictureInPicture = true;
    video.setAttribute("aria-label", `Clip ${side}`);
    screen.replaceChildren(video);
    const clip = {video, side, last: 0, ready: false, failed: false,
        framesBefore: record.frames[side], droppedBefore: record.dropped[side]};
    const mine = () => index === pairIndex && clips && clips[side] === clip;

    video.addEventListener("loadeddata", () => {
        if (mine()) {
            clip.ready = true;
            box.querySelector("input").max = video.duration;
            draw();
        }
    });
    video.addEventListener("error", () => { fail(); });
    video.addEventListener("seeking", () => { clip.last = video.currentTime; });
    video.addEventListener("seeked", () => { clip.last = video.currentTime; if (mine()) { drawTime(side); } });
    video.addEventListener("timeupdate", () => { if (mine()) { watched(clip); } });
    video.addEventListener("pause", () => { if (mine()) { watched(clip); draw(); } });
    video.addEventListener("play", () => { if (mine()) { draw(); } });
    video.addEventListener("ended", () => { if (mine()) { watched(clip); ended(side); } });

    const fail = () => {
        if (mine() && !clip.failed) {
            clip.failed = true;
            const text = document.createElement("p");
            text.textContent = "This clip could not be loaded.";
            screen.replaceChildren(text);
            draw();
        }
    };
    load(id).then((url) => { if (mine()) { video.src = url; } }, fail);
    return clip;
}

function watched(clip) {
    const video = clip.video;
    const step = video.currentTime - clip.last;
    clip.last = video.currentTime;
    if (step > 0 && step < 2 && !video.seeking) {
        const before = unlocked();
        record.watched[clip.side] += step;
        if (video.playbackRate < 1) {
            record.half_speed[clip.side] += step;
        }
        if (document.body.classList.contains("is-large")) {
            record.large[clip.side] += step;
        }
        if (unlocked() !== before) {
            toast("");             // "Watch at least 8 seconds" would be out of date now
            save();
        }
    }
    drawTime(clip.side);
    drawLock();
    hold();
}

function enough(side) {
    const duration = clips[side].video.duration;
    return record.watched[side] >= Math.min(NEEDED, Number.isFinite(duration) ? duration * 0.95 : NEEDED);
}

function unlocked() {
    return SIDES.every((side) => enough(side));
}

/* If one clip runs ahead while both play, that one waits; so no side is touched more than the other. */
function hold() {
    if (mode !== "both" || SIDES.some((side) => clips[side].video.paused)) {
        return;
    }
    const ahead = clips.A.video.currentTime - clips.B.video.currentTime;
    if (Math.abs(ahead) > DRIFT) {
        const video = clips[ahead > 0 ? "A" : "B"].video;
        const mine = token;
        event("wait", ahead > 0 ? "A" : "B", Math.abs(ahead));
        video.pause();
        setTimeout(() => {
            if (mine === token && !paused.length) {
                start(video);
            }
        }, Math.abs(ahead) * 1000 / video.playbackRate);
    }
}

function start(video) {
    const promise = video.play();
    if (promise) {
        promise.catch(() => {});       // a pause right after, or a clip that failed
    }
}

function begun(side) {
    if (clips[side].video.currentTime < START) {
        record.starts[side] += 1;
    }
}

/* ---------- playing ---------- */

function stopAll() {
    token += 1;
    paused = [];
    for (const side of SIDES) {
        clips[side].video.pause();
    }
}

function rewind(video) {
    if (video.currentTime === 0) {
        return Promise.resolve();
    }
    return new Promise((resolve) => {
        video.addEventListener("seeked", resolve, {once: true});
        video.currentTime = 0;
    });
}

async function play(what) {
    if (!clips || SIDES.some((side) => !clips[side].ready)) {
        toast("The clips are still loading.");
        return;
    }
    stopAll();
    const mine = token;
    mode = what;
    latest = what;
    if (what === "turn" || what === "both") {
        usual = what;
    }
    const first = what === "both" ? SIDES : [what === "turn" ? pairs[index].first : what];
    active = what === "both" ? null : first[0];
    if (record.first_played === null) {
        record.first_played = what === "both" ? "both" : first[0];
    }
    event("play", what, clips.A.video.playbackRate);
    const back = what === "turn" ? SIDES : first;
    await Promise.all(back.map((side) => rewind(clips[side].video)));
    if (mine !== token) {
        return;
    }
    for (const side of first) {
        begun(side);
        start(clips[side].video);
    }
    draw();
}

function ended(side) {
    event("end", side);
    if (mode === "turn" && side === pairs[index].first) {
        active = other(side);
        begun(active);
        start(clips[active].video);
    } else if (SIDES.every((each) => clips[each].video.paused)) {
        mode = null;
    }
    draw();
}

function playing() {
    return clips ? SIDES.filter((side) => !clips[side].video.paused) : [];
}

function toggle() {
    const now = playing();
    if (now.length) {
        const all = mode === "both" ? SIDES.filter((side) => !clips[side].video.ended) : now;
        stopAll();
        paused = all;
        event("pause", mode, clips[now[0]].video.currentTime);
        draw();
    } else if (paused.length) {
        const again = paused;
        paused = [];
        token += 1;
        event("go on", mode, clips[again[0]].video.currentTime);
        for (const side of again) {
            begun(side);
            start(clips[side].video);
        }
    } else {
        play(usual);
    }
}

function seek(side, time) {
    const sides = mode === "both" ? SIDES : [side];
    for (const each of sides) {
        const video = clips[each].video;
        video.currentTime = Math.max(0, Math.min(video.duration - 0.05, time));
    }
    event("seek", sides.length > 1 ? "both" : side, time);
    if (mode !== "both" && active !== side) {
        stopAll();
        active = side;
        mode = side;
        paused = [side];
    } else if (!playing().length && !paused.length) {
        mode = mode || side;
        active = mode === "both" ? null : side;
        paused = sides;
    }
    draw();
}

function half() {
    const rate = clips.A.video.playbackRate < 1 ? 1 : 0.5;
    for (const side of SIDES) {
        clips[side].video.playbackRate = rate;
    }
    event("speed", rate);
    draw();
}

function large(on) {
    document.body.classList.toggle("is-large", on);
    if (record) {
        event("large", on ? 1 : 0);
        if (on && mode !== "both" && !active) {
            active = pairs[index].first;
        }
    }
    draw();
}

/* ---------- marks ---------- */

function mark(verdict) {
    if (!clips) {
        return;
    }
    const together = mode === "both";
    const side = together ? null : active;     // which of the two was meant is asked, never guessed
    if (!together && !side) {
        toast("Play a clip first, then mark the moment.");
        return;
    }
    const video = clips[side || "A"].video;
    marking = {clip: side, t: video.currentTime, verdict: verdict || null, together, rate: video.playbackRate};
    record.marks.push(marking);
    save();
    drawMarks();
    ask();
}

function ask() {
    clearTimeout(askTimer);
    if (marking && marking.verdict && marking.clip) {
        toast(`${marking.clip} at ${marking.t.toFixed(1)} s marked as ${marking.verdict}.`);
        marking = null;
    }
    show($("ask"), Boolean(marking));
    if (!marking) {
        return;
    }
    toast("");
    show($("ask-side"), marking.together);
    $("ask-text").textContent = marking.together
        ? `Moment at ${marking.t.toFixed(1)} s. Which clip, and how did it look?`
        : `${marking.clip} at ${marking.t.toFixed(1)} s. How did it look?`;
    for (const side of SIDES) {
        $(`ask-${side}`).setAttribute("aria-pressed", String(marking.clip === side));
    }
    $("ask-good").setAttribute("aria-pressed", String(marking.verdict === "good"));
    $("ask-bad").setAttribute("aria-pressed", String(marking.verdict === "bad"));
    askTimer = setTimeout(() => {
        marking = null;
        show($("ask"), false);
        toast("The moment is kept as it is.");
    }, ASK_TIME);
}

function answerMark(change) {
    Object.assign(marking, change);
    save();
    ask();
    drawMarks();
}

function dropMark(one) {
    record.marks = record.marks.filter((each) => each !== one);
    if (marking === one) {
        marking = null;
        ask();
    }
    save();
    drawMarks();
}

/* ---------- answers ---------- */

function choose(choice) {
    if (choice !== "skip" && !unlocked()) {
        toast("Watch at least 8 seconds of both clips first.");
        return;
    }
    count();
    record.choice = choice;
    record.choice_seconds = record.seconds;
    record.chosen_at = record.at;
    event("choice", choice);
    save();
    draw();
    toast(`${CHOICES[choice]}. Press N for the next pair.`);
}

function next() {
    if (record && record.choice === null) {
        toast(unlocked() ? "Choose an answer first." : "Watch at least 8 seconds of both clips first.");
        return;
    }
    forward();
}

/* To the next pair, by way of a rest where a block ends and the next one is still ahead. */
function forward() {
    const to = index + 1;
    if (stops.includes(to) && to < pairs.length && !isAnswered(pairs[to])) {
        rest(to);
    } else {
        go(to);
    }
}

function rest(to) {
    leave();
    index = -1;
    resting = to;
    document.body.classList.remove("is-large");
    show($("pair"), false);
    const left = stops.filter((stop) => stop > to);
    $("rest-title").textContent = `${to} of ${pairs.length} done`;
    $("rest-text").textContent = "This is a good place to stop: the pairs so far make a complete part, and your "
        + `answers are saved. The next such place comes after ${(left[0] || pairs.length) - to} more pairs. `
        + "Going on makes the result surer, and you can go on on another day as well.";
    show($("rest"), true);
    window.scrollTo(0, 0);
    $("rest-title").focus({preventScroll: true});
}

function setReason(name, side, verdict) {
    const row = record.reasons[name] || {};
    if (row[side] === verdict) {
        delete row[side];
    } else {
        row[side] = verdict;
    }
    record.reasons[name] = row;
    save();
    drawReasons();
}

/* ---------- going from pair to pair ---------- */

function fresh(pair) {
    const zero = () => ({A: 0, B: 0});
    return {pair: pair.pair, a: pair.a, b: pair.b, rev: 0, choice: null, reasons: {}, note: "", marks: [],
        first_played: null, first_offered: pair.first, seconds: 0, choice_seconds: null, chosen_at: null, visits: 0,
        starts: zero(), watched: zero(), half_speed: zero(), large: zero(), frames: zero(), dropped: zero(),
        events: []};
}

function leave() {
    if (!record) {
        return;
    }
    if (clips) {
        stopAll();
        save();
        for (const side of SIDES) {
            clips[side].video.removeAttribute("src");
            clips[side].video.load();
        }
    }
    clearTimeout(askTimer);
    clearTimeout(noteTimer);
    marking = null;
    record = null;
    clips = null;
    mode = null;
    latest = null;
    active = null;
}

function go(to) {
    leave();
    index = Math.max(0, to);
    resting = -1;
    show($("intro"), false);
    show($("rest"), false);
    show($("finish"), index >= pairs.length);
    show($("pair"), index < pairs.length);
    tidy();
    if (index >= pairs.length) {
        document.body.classList.remove("is-large");
        finish();
        return;
    }
    const pair = pairs[index];
    record = Object.assign(fresh(pair), JSON.parse(JSON.stringify(saved[pair.pair] || {})));
    record.visits += 1;
    shownAt = performance.now();
    visibleBefore = record.seconds * 1000;
    visibleSince = document.hidden ? 0 : shownAt;
    event("shown", record.visits);
    clips = {A: setUpClip("A", pair.a, index), B: setUpClip("B", pair.b, index)};
    if (index + 1 < pairs.length) {
        const following = pairs[index + 1];
        Promise.allSettled([load(pair.a), load(pair.b)]).then(() => {
            if (pairs[index + 1] === following) {
                load(following.a).catch(() => {});
                load(following.b).catch(() => {});
            }
        });
    }
    const done = answered();
    $("progress").textContent = `${index + 1} of ${pairs.length}`;
    $("bar-done").style.width = `${100 * done / pairs.length}%`;
    $("turn-label").textContent = `${pair.first} then ${other(pair.first)}`;
    $("note").value = record.note;
    ask();
    toast("");
    drawReasons();
    drawMarks();
    draw();
    window.scrollTo(0, 0);
    $("progress").focus({preventScroll: true});
}

function isAnswered(pair) {
    return Boolean(saved[pair.pair]) && saved[pair.pair].choice !== null;
}

function answered() {
    return pairs.filter(isAnswered).length;
}

function finish() {
    const open = pairs.length - answered();
    $("finish-text").textContent = open
        ? `Your answers are saved. ${open} of ${pairs.length} pairs have no answer yet; reload this page to go to them.`
        : "All your answers are saved. You can close this page.";
    document.querySelector("#finish h1").focus();
}

/* ---------- drawing ---------- */

function toast(text) {
    $("toast").textContent = text;
}

function drawTime(side) {
    const video = clips[side].video;
    const box = figure(side);
    const length = Number.isFinite(video.duration) ? video.duration : 0;
    box.querySelector(".time").textContent = clips[side].ready
        ? `${video.currentTime.toFixed(1)} of ${length.toFixed(0)} s` : clips[side].failed ? "" : "Loading";
    const slider = box.querySelector("input");
    slider.value = video.currentTime;
    slider.setAttribute("aria-valuetext", `${video.currentTime.toFixed(1)} seconds`);
}

function drawLock() {
    const open = unlocked();
    for (const button of document.querySelectorAll("#answers button")) {
        button.disabled = !open;
    }
    $("next").disabled = record.choice === null;
    $("lock").textContent = open ? "" : "Unlocks after 8 seconds of each clip. Watched so far: "
        + SIDES.map((side) => `${side} ${Math.floor(record.watched[side])} s`).join(", ");
}

function draw() {
    if (!clips) {
        return;
    }
    const now = playing();
    for (const side of SIDES) {
        figure(side).classList.toggle("active", mode === "both" || active === side);
        drawTime(side);
    }
    document.body.classList.toggle("one", mode !== "both" && active !== null);
    $("play-label").textContent = now.length ? "Pause" : paused.length ? "Go on" : "Play";
    for (const [id, name] of [["turn", "turn"], ["together", "both"], ["only-A", "A"], ["only-B", "B"]]) {
        $(id).classList.toggle("current", mode === name);
    }
    $("half").setAttribute("aria-pressed", String(clips.A.video.playbackRate < 1));
    $("large").setAttribute("aria-pressed", String(document.body.classList.contains("is-large")));
    for (const button of document.querySelectorAll("#answers button")) {
        button.setAttribute("aria-pressed", String(button.dataset.choice === record.choice));
    }
    show($("skip"), SIDES.some((side) => clips[side].failed) && record.choice === null);
    $("back").disabled = index === 0;
    drawLock();
    status();
}

function drawReasons() {
    for (const button of document.querySelectorAll("#reasons button")) {
        const {name, side, verdict} = button.dataset;
        button.setAttribute("aria-pressed", String((record.reasons[name] || {})[side] === verdict));
    }
}

function drawMarks() {
    show($("no-moments"), !record.marks.length);
    $("moment-list").replaceChildren(...record.marks.map((one) => {
        const item = document.createElement("li");
        const text = `${one.clip || "A or B"} ${one.t.toFixed(1)} s${one.verdict ? `, ${one.verdict}` : ""}`;
        item.append(button(text, "Go to this moment", () => {
            if (clips.A.ready && clips.B.ready) {
                seek(one.clip || "A", one.t - 1);
            }
        }), button("Remove", `Remove ${text}`, () => dropMark(one)));
        return item;
    }));
    for (const side of SIDES) {
        const length = (clips && clips[side].video.duration) || 20;
        figure(side).querySelector(".ticks").replaceChildren(...record.marks
            .filter((one) => one.clip === side || one.clip === null).map((one) => {
                const tick = document.createElement("i");
                tick.style.left = `${100 * one.t / length}%`;
                return tick;
            }));
    }
}

function button(text, label, action) {
    const element = document.createElement("button");
    element.type = "button";
    element.textContent = text;
    element.setAttribute("aria-label", label);
    element.title = label;
    element.addEventListener("click", action);
    return element;
}

/* ---------- controls ---------- */

for (const [name, label] of REASONS) {
    const row = document.createElement("tr");
    const head = document.createElement("th");
    head.scope = "row";
    head.textContent = label;
    row.append(head);
    for (const side of SIDES) {
        const cell = document.createElement("td");
        for (const verdict of ["good", "bad"]) {
            const element = button(verdict === "good" ? "Good" : "Bad", `${label} in ${side}: ${verdict}`,
                () => setReason(name, side, verdict));
            Object.assign(element.dataset, {name, side, verdict});
            cell.append(element, " ");
        }
        row.append(cell);
    }
    $("reasons").append(row);
}

const ACTIONS = {
    play: toggle,
    turn: () => play("turn"),
    together: () => play("both"),
    "only-A": () => play("A"),
    "only-B": () => play("B"),
    replay: () => play(latest || usual),
    half,
    large: () => large(!document.body.classList.contains("is-large")),
    mark: () => mark(null),
    "ask-A": () => marking && answerMark({clip: "A"}),
    "ask-B": () => marking && answerMark({clip: "B"}),
    "ask-good": () => marking && answerMark({verdict: "good"}),
    "ask-bad": () => marking && answerMark({verdict: "bad"}),
    "ask-drop": () => marking && dropMark(marking),
    back: () => index > 0 && go(index - 1),
    next,
    skip: () => { choose("skip"); forward(); },
    "rest-on": () => go(resting),
    "finish-back": () => go(pairs.length - 1),
    begin: () => go(firstOpen()),
    reload: () => location.reload(),
};
for (const [id, action] of Object.entries(ACTIONS)) {
    $(id).addEventListener("click", action);
}
for (const element of document.querySelectorAll("#answers button")) {
    element.addEventListener("click", () => choose(element.dataset.choice));
}
/* After a click with the mouse the space bar shall play, not press the same button again. */
document.addEventListener("click", (click) => {
    const element = click.target.closest("button");
    if (element && click.detail > 0) {
        element.blur();
    }
});

const KEYS = {" ": "play", t: "turn", s: "together", a: "only-A", b: "only-B", r: "replay", h: "half", f: "large",
    m: "mark", n: "next", p: "back", enter: "next"};
const ANSWER_KEYS = {1: "A2", 2: "A1", 3: "0", 4: "B1", 5: "B2"};

document.addEventListener("keydown", (key) => {
    if (key.ctrlKey || key.metaKey || key.altKey || key.isComposing) {
        return;
    }
    const name = key.key.toLowerCase();
    const at = key.target;
    if (at.tagName === "TEXTAREA") {
        if (name === "escape") {
            at.blur();
        }
        return;
    }
    if ((name === " " || name === "enter") && at.tagName === "BUTTON") {
        return;                         // the button in focus is pressed by the browser
    }
    if (!$("finish").hidden) {
        if (name === "p") {
            go(pairs.length - 1);
        }
        return;
    }
    if (!$("rest").hidden) {
        if (name === "n" || name === "enter") {
            go(resting);
        } else if (name === "p") {
            go(resting - 1);
        }
        return;
    }
    if (!record || key.repeat && name !== "arrowleft" && name !== "arrowright") {
        if (record && name === " ") {
            key.preventDefault();
        }
        return;
    }
    let action = null;
    if (marking && (name === "g" || name === "x")) {
        action = () => answerMark({verdict: name === "g" ? "good" : "bad"});
    } else if (marking && name === "u") {
        action = () => dropMark(marking);
    } else if (marking && marking.together && (name === "a" || name === "b")) {
        action = () => answerMark({clip: name.toUpperCase()});
    } else if (name === "g" || name === "x") {
        action = () => mark(name === "g" ? "good" : "bad");
    } else if (name === "escape") {
        action = () => document.body.classList.contains("is-large") && large(false);
    } else if (ANSWER_KEYS[name]) {
        action = () => choose(ANSWER_KEYS[name]);
    } else if ((name === "arrowleft" || name === "arrowright") && at.type !== "range") {
        const side = active || "A";
        action = () => clips.A.ready && clips.B.ready
            && seek(side, clips[side].video.currentTime + (name === "arrowleft" ? -1 : 1));
    } else if (KEYS[name]) {
        action = ACTIONS[KEYS[name]];
    }
    if (action) {
        key.preventDefault();
        action();
    }
});

for (const side of SIDES) {
    const box = figure(side);
    box.querySelector("input").addEventListener("input", (input) => {
        if (clips && clips[side].ready) {
            seek(side, Number(input.target.value));
        }
    });
    const screen = box.querySelector(".screen");
    screen.addEventListener("click", () => {
        if (clips && (mode === "both" || active === side) && (playing().length || paused.length)) {
            toggle();
        } else if (clips) {
            play(side);
        }
    });
    screen.addEventListener("contextmenu", (menu) => menu.preventDefault());
}

let noteTimer = 0;
$("note").addEventListener("input", () => {
    record.note = $("note").value;
    clearTimeout(noteTimer);
    noteTimer = setTimeout(save, 500);
});

document.addEventListener("visibilitychange", () => {
    if (!record) {
        return;
    }
    if (document.hidden) {
        count();
        visibleSince = 0;
    } else {
        visibleSince = performance.now();
    }
    event(document.hidden ? "hidden" : "visible");
});
window.addEventListener("pagehide", () => {
    if (record) {
        count();
        record.rev += 1;
        waiting.set(record.pair, record);
    }
    for (const body of waiting.values()) {
        navigator.sendBeacon("/api/save", new Blob([JSON.stringify(body)], {type: "application/json"}));
    }
});
window.addEventListener("beforeunload", (unload) => {
    if (failing) {
        unload.preventDefault();
    }
});

/* ---------- one tab only ---------- */

const tabs = "BroadcastChannel" in window ? new BroadcastChannel("clips") : null;

function giveWay() {
    leave();
    index = -1;
    document.body.classList.remove("is-large");
    for (const id of ["intro", "rest", "finish", "pair"]) {
        show($(id), false);
    }
    $("trouble-title").textContent = "The test is open in another tab";
    $("trouble-text").textContent = failing
        ? "Please go on in the other tab. An answer of this one is not saved yet: leave it open until the server runs "
            + "again."
        : "Your answers are saved. Please go on in the other tab and close this one.";
    $("reload").textContent = "Go on here instead";
    show($("trouble"), true);
    tidy();
}

if (tabs) {
    tabs.addEventListener("message", giveWay);
}
window.addEventListener("pageshow", (shown) => {
    if (shown.persisted) {
        location.reload();
    }
});

/* ---------- the beginning ---------- */

function firstOpen() {
    const at = pairs.findIndex((pair) => !isAnswered(pair));
    return at < 0 ? pairs.length : at;
}

async function open() {
    if (tabs) {
        tabs.postMessage("here");
        await new Promise((resolve) => setTimeout(resolve, GIVE_WAY));
    }
    try {
        const answer = await fetch("/api/state");
        if (!answer.ok) {
            throw new Error();
        }
        const state = await answer.json();
        pairs = state.pairs;
        stops = state.stops;
        for (const row of Object.values(state.saved)) {
            saved[row.pair] = row;
        }
    } catch (error) {
        $("trouble-text").textContent = "The test's server does not answer.";
        show($("trouble"), true);
        return;
    }
    const done = answered();
    $("intro-length").textContent = (done ? `You have answered ${done} of ${pairs.length}. ` : "")
        + `There are ${pairs.length} pairs, about ${MINUTES} minutes each. `
        + (stops.length > 1 ? `Good places to stop come after ${stops.slice(0, -1).join(" and ")}. ` : "")
        + "Every answer is saved at once, so you can stop at any time and go on later.";
    $("begin").textContent = done ? "Go on" : "Start";
    show($("intro"), true);
    $("begin").focus();
    const at = firstOpen();
    if (at < pairs.length) {
        load(pairs[at].a).catch(() => {});
        load(pairs[at].b).catch(() => {});
    }
}

open();
