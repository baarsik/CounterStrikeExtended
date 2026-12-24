'use strict';

// Checks of the navigation viewer's logic: runs the script of viewer.html with
// stand-ins for the browser and WebGL, on a small export made up here. How the
// page sets up its programs and reads its vertices is checked, not what it draws.
//
// usage: node nav_viewer_tests.js <viewer.html> [export.nav.json]...
// Of exports named, the page's routes are compared with the library's.

const fs = require('fs');
const vm = require('vm');

const CanvasWidth = 800;
const CanvasHeight = 600;

let failures = 0;

function check(condition, what) {
    if (!condition) {
        console.error(`nav_viewer_tests.js: check failed: ${what}`);
        failures++;
    }
}

// ---------------------------------------------------------------- a browser's part

class FakeElement {
    constructor() {
        this.style = {};
        this.children = [];
        this.textContent = '';
        this.classList = { toggle() {} };
        this.listeners = new Map();
        this.clientWidth = CanvasWidth;
        this.clientHeight = CanvasHeight;
    }

    append(...children) {
        this.children.push(...children);
    }

    replaceChildren(...children) {
        this.children = children;
    }

    addEventListener(name, listener) {
        this.listeners.set(name, listener);
    }

    setAttribute() {}
    scrollIntoView() {}

    querySelectorAll() {
        return [];
    }

    // All text in it, as a reader sees it.
    get text() {
        return this.textContent + this.children.map(child => (child instanceof FakeElement ? child.text : child))
            .join(' ');
    }
}

const VertexAttributes = 8;
const FloatBytes = 4;

// WebGL's part: programs have the attributes and uniforms their shaders declare,
// and a draw call checks that all is set that it reads. compileLog gives what is
// wrong with a shader's text, linkLog what is wrong with every program, and the
// context is lost at the first call of losesAt.
class FakeWebGl {
    constructor({ compileLog = () => '', linkLog = '', losesAt = '' } = {}) {
        Object.assign(this, { compileLog, linkLog, losesAt, lost: false, shaders: new Set(), programs: new Set(),
            program: null, buffer: null, arrays: Array.from({ length: VertexAttributes }, () => ({ on: false })),
            draws: 0 });
        // Constants are their own names, and other functions do nothing.
        return new Proxy(this, {
            get: (target, name) => {
                if (name in target && typeof target[name] !== 'function') {
                    return target[name];
                }

                if (/^[A-Z_]+$/.test(name)) {
                    return name;
                }

                return (...values) => {
                    target.lost = target.lost || name === target.losesAt;
                    return name in target ? target[name](...values) : undefined;
                };
            },
        });
    }

    isContextLost() {
        return this.lost;
    }

    restore() {
        Object.assign(this, { lost: false, losesAt: '' });
        this.shaders.clear();
        this.programs.clear();
    }

    createShader(type) {
        return this.lost ? null : this.keep(this.shaders, { type });
    }

    createProgram() {
        return this.lost ? null : this.keep(this.programs, { shaders: new Set(), bound: new Map(), linked: false });
    }

    createBuffer() {
        return this.lost ? null : { bytes: 0 };
    }

    keep(all, made) {
        all.add(made);
        return made;
    }

    shaderSource(shader, text) {
        shader.text = text;
    }

    getShaderParameter(shader) {
        return this.lost ? null : this.compileLog(shader.text) === '';
    }

    getShaderInfoLog(shader) {
        return this.lost ? null : this.compileLog(shader.text);
    }

    attachShader(program, shader) {
        program.shaders.add(shader);
    }

    detachShader(program, shader) {
        check(program.shaders.delete(shader), 'only an attached shader is detached');
    }

    deleteShader(shader) {
        this.shaders.delete(shader);
    }

    deleteProgram(program) {
        this.programs.delete(program);
    }

    bindAttribLocation(program, location, name) {
        program.bound.set(name, location);
    }

    linkProgram(program) {
        const texts = [...program.shaders].map(shader => shader.text);
        const declared = word => texts.flatMap(text =>
            [...text.matchAll(new RegExp(`^${word} \\w+ (\\w+);`, 'gm'))].map(match => match[1]));
        program.linked = this.linkLog === '' && texts.every(text => this.compileLog(text) === '');
        program.attributes = declared('attribute');
        program.uniforms = new Map(declared('uniform').map(name => [name, { program, isSet: false }]));
    }

    getProgramParameter(program) {
        return this.lost ? null : program.linked;
    }

    getProgramInfoLog() {
        return this.lost ? null : this.linkLog;
    }

    getAttribLocation(program, name) {
        check(this.lost || program.linked, 'only a linked program is asked for its attributes');
        return !this.lost && program.attributes.includes(name) ? program.bound.get(name) : -1;
    }

    getUniformLocation(program, name) {
        check(this.lost || program.linked, 'only a linked program is asked for its uniforms');
        return (!this.lost && program.uniforms.get(name)) || null;
    }

    useProgram(program) {
        this.program = program;
    }

    bindBuffer(target, buffer) {
        this.buffer = buffer;
    }

    bufferData(target, values) {
        if (!this.lost) {
            this.buffer.bytes = values.byteLength;
        }
    }

    enableVertexAttribArray(location) {
        this.arrays[location].on = true;
    }

    disableVertexAttribArray(location) {
        this.arrays[location].on = false;
    }

    vertexAttribPointer(location, size, type, normalized, stride, offset) {
        const bytes = type === 'FLOAT' ? size * FloatBytes : size;
        Object.assign(this.arrays[location], { buffer: this.buffer, stride, offset, bytes });
    }

    setUniform(location) {
        check(location !== undefined && location !== null && location.program === this.program,
            'only uniforms of the program in use are set');
        if (location) {
            location.isSet = true;
        }
    }

    uniformMatrix4fv(location) {
        this.setUniform(location);
    }

    uniform1f(location) {
        this.setUniform(location);
    }

    uniform2f(location) {
        this.setUniform(location);
    }

    uniform2fv(location) {
        this.setUniform(location);
    }

    uniform4f(location) {
        this.setUniform(location);
    }

    drawArrays(mode, first, count) {
        const { attributes, bound, uniforms } = this.program;
        this.draws++;
        check([...uniforms.values()].every(uniform => uniform.isSet), 'all uniforms are set before drawing');
        check(this.arrays.filter(array => array.on).length === attributes.length,
            'as many attributes are read as the program has');
        let end = 0;
        for (const name of attributes) {
            const array = this.arrays[bound.get(name)];
            check(array.on && array.offset === end && array.buffer.bytes === count * array.stride,
                `the vertices drawn hold ${name} after the attribute before`);
            end += array.bytes;
        }

        check(end === this.arrays[0].stride, 'the attributes read all of a vertex');
    }
}

// Opens the page: its functions and state. hash is the address's fragment, kept
// what the browser's storage holds and gl what the page draws with. drawFrames
// draws what the page asked for.
function openPage(html, { hash = '', kept = {}, gl = new FakeWebGl() } = {}) {
    const elements = new Map();
    const storage = new Map(Object.entries(kept));
    const frames = [];
    const context = vm.createContext({
        console,
        document: {
            getElementById: id => {
                if (!elements.has(id)) {
                    elements.set(id, Object.assign(new FakeElement(), { getContext: () => gl }));
                }

                return elements.get(id);
            },
            createElement: () => new FakeElement(),
        },
        window: { addEventListener() {} },
        navigator: {},
        location: { hash },
        history: { replaceState() {} },
        localStorage: {
            getItem: name => (storage.has(name) ? storage.get(name) : null),
            setItem: (name, value) => storage.set(name, value),
        },
        requestAnimationFrame: frame => frames.push(frame),
        setTimeout: () => 0,
        clearTimeout() {},
        ResizeObserver: class {
            observe() {}
        },
        HTMLInputElement: FakeElement,
    });
    const script = html.split('<script>')[1].split('</script>')[0];
    vm.runInContext(`${script}\nglobalThis.page = { state, readNavigation, checkRoutes, addressText, openText, isOn, `
        + 'click, choose, hitSurface, keepChoice, planRoute, select, describe, ChoicesKey };', context);
    const drawFrames = () => frames.splice(0).forEach(frame => frame());
    return { ...context.page, element: id => context.document.getElementById(id), storage, drawFrames };
}

// ---------------------------------------------------------------- an export

const WaterArea = 2;
const WalledArea = 3;
const ConditionalArea = 8;
const PitArea = 16;

// A square seen from above, as the numbers of its four corners.
const facingUp = first => [first, first + 1, first + 2, first, first + 2, first + 3];

// Two areas side by side, one under water below them and one under a wall. A
// piece of the world above them all, off to a side, gives the map its height.
function makeExport() {
    const corners = (x, z) => [x, 0, z, x, 100, z, x + 100, 100, z, x + 100, 0, z];
    const area = (x, z, flags) => ({ lo: [x, 0], hi: [x + 100, 100], base: z, slope: [0, 0], flags });
    return {
        format: 'botbrain-nav', version: 1, map: 'test', crc: '00000001',
        ability: { speed: 250, walk: 250, duck: 0.333, gravity: 800, jump: 268.33, heuristic: 1000 },
        vertices: [...corners(-900, 100), ...corners(200, -20), ...corners(300, 50)],
        groups: [
            { model: 0, class: 'worldspawn', origin: [0, 0, 0], triangles: facingUp(0) },
            { model: 1, class: 'func_water', origin: [0, 0, 0], triangles: facingUp(4) },
            { model: 2, class: 'func_wall', origin: [0, 0, 0], triangles: facingUp(8) },
        ],
        areas: [area(0, 0, 0), area(100, 0, 0), area(200, -60, 2), area(300, 0, 0)],
        moves: ['walk', 'crouch', 'drop'],
        links: [
            { a: 0, b: 1, m: 0, from: [95, 50, 0], to: [105, 50, 0], s: 0.04 },
            { a: 1, b: 0, m: 0, from: [105, 50, 0], to: [95, 50, 0], s: 0.04 },
            { a: 1, b: 2, m: 2, from: [195, 50, 0], to: [205, 50, -60], s: 0.5 },
            { a: 2, b: 1, m: 0, from: [205, 50, -60], to: [195, 50, 0], s: null },
        ],
        goals: [],
        routes: [
            { name: 'into the water', from: [50, 50, 0], to: [250, 50, -60], fromArea: 0, toArea: 2, found: true,
                cost: 1.08, length: 210, points: [[50, 50, 0, 0], [250, 50, -60, 0]] },
            // An end above the ground, for which the library took the area
            // that is not the nearest.
            { name: 'to a spawn', from: [50, 50, 0], to: [98, 50, 40], fromArea: 0, toArea: 1, found: true, cost: 0.22,
                length: 60, points: [[50, 50, 0, 0], [98, 50, 40, 0]] },
            { name: 'out of the water', from: [250, 50, -60], to: [50, 50, 0], fromArea: 2, toArea: 0, found: false,
                cost: null, length: 0, points: [] },
        ],
        findings: [],
        stuck: [],
    };
}

// A walkway of four areas. A breakable fills the third, so that two links lead
// through it, and stands with another before the fourth. A way around over a
// fifth area takes longer. The numbers are those the library's rule gives.
function makeBreakablesExport() {
    const area = (x, y, flags) => ({ lo: [x, y], hi: [x + 100, y + 100], base: 0, slope: [0, 0], flags });
    const link = (a, b, x, more) => ({ a, b, m: 0, from: [x - 5, 50, 0], to: [x + 5, 50, 0], s: 0.04, ...more });
    return {
        ...makeExport(),
        areas: [area(0, 0, 0), area(100, 0, 0), area(200, 0, ConditionalArea), area(300, 0, 0), area(100, 100, 0)],
        links: [
            link(0, 1, 100),
            link(1, 2, 200, { breaks: [1] }),
            link(2, 3, 300, { breaks: [1, 2] }),
            { a: 0, b: 4, m: 0, from: [95, 50, 0], to: [105, 150, 0], s: 0.5 },
            { a: 4, b: 3, m: 0, from: [195, 150, 0], to: [305, 50, 0], s: 20 },
        ],
        breakables: [{ model: 1, health: 20, seconds: 3 }, { model: 2, health: 50, seconds: 4 }],
        routes: [{ name: 'through', from: [50, 50, 0], to: [350, 50, 0], fromArea: 0, toArea: 3, found: true,
            cost: 0.18 + 0.04 + 0.36 + 3 + 0.04 + 0.36 + 4 + 0.04, length: 300,
            points: [[50, 50, 0, 0], [350, 50, 0, 0]] }],
    };
}

// The walkway of makeBreakablesExport with nothing in its way, but with jumps
// instead: after the first one the legs rest for the second, and the third is low.
function makeJumpsExport() {
    const file = makeBreakablesExport();
    file.moves = ['walk', 'jump', 'crouchjump'];
    file.breakables = [];
    file.links.forEach(link => { delete link.breaks; });
    Object.assign(file.links[0], { m: 2, s: 0.75, rise: 58, rest: 1.25, flight: 0.5 });
    Object.assign(file.links[1], { m: 2, s: 0.75, rise: 58, rest: 1.25, flight: 0.5 });
    Object.assign(file.links[2], { m: 1, s: 0.5, rise: 30, flight: 0.5 });
    file.routes[0].cost = 0.18 + 0.75 + 0.36 + (1.25 - 0.5 - 0.36) + 0.75 + 0.36 + 0.5;
    return file;
}

// The ground of makeExport with a ladder between its second and fourth area.
function makeLadderExport() {
    const file = makeExport();
    file.moves = ['walk', 'crouch', 'drop', 'ladder'];
    file.links.push({ a: 1, b: 3, m: 3, from: [195, 50, 0], to: [305, 50, 100], s: 1, record: 1 });
    file.ladders = [{ mins: [0, 0, 0], maxs: [32, 4, 90], front: 1 },
        { mins: [196, 34, 0], maxs: [200, 66.4, 100], front: -1 }];
    return file;
}

// The ground of makeExport with a learned way over the water, by which the
// ladders' numbers are not those of the ways.
function makeWaysExport() {
    const file = makeLadderExport();
    file.moves.push('way');
    file.links.push({ a: 1, b: 3, m: 4, from: [195, 50, 0], to: [305, 50, 0], s: 0.75, record: 2 });
    const way = { takeoff: [198, 50, 0], landing: [305, 50, 0], style: 'jump', speed: 210, people: 12 };
    file.ways = [way, { ...way, people: 1 }, { ...way, style: 'jumpduck' }];
    file.routes.push({ name: 'over the water', from: [150, 50, 0], to: [350, 50, 0], fromArea: 1, toArea: 3,
        found: true, cost: 0.18 + 0.75, length: 200, points: [[150, 50, 0, 0], [350, 50, 0, 0]] });
    return file;
}

// The ground of makeExport with a ride from its second to its fourth area, for
// which the lift comes down first, and one that its pit closes. The lift's number
// is not that of the ladder.
function makeLiftExport() {
    const file = makeLadderExport();
    file.moves.push('ride', 'teleport');
    file.areas[2].flags = PitArea;
    file.links[2].shut = true;
    file.links[4] = { a: 1, b: 3, m: 4, from: [195, 50, 0], to: [305, 50, 0], s: 8.5, wait: 7.25, record: 0 };
    file.ladders = [];
    file.movers = [{ model: 2, mins: [200, 0, -8], maxs: [300, 100, 0], seconds: 5.25, stops: [
        { floor: 120, button: 0, boardings: [] },
        { floor: 0, button: 7, boardings: [[195, 50, 0]] }] }];
    file.routes = [
        { name: 'over the lift', from: [150, 50, 0], to: [350, 50, 0], fromArea: 1, toArea: 3, found: true,
            cost: 0.18 + 7.25 + 8.5, length: 200, points: [[150, 50, 0, 0], [350, 50, 0, 4]] },
        { name: 'into the pit', from: [150, 50, 0], to: [250, 50, -60], fromArea: 1, toArea: 2, found: false,
            cost: null, length: 0, points: [] },
    ];
    return file;
}

// The same ground with other area numbers, as another generator gives it.
function renumbered(file) {
    const last = file.areas.length - 1;
    const other = structuredClone(file);
    other.areas.reverse();
    for (const link of other.links) {
        link.a = last - link.a;
        link.b = last - link.b;
    }

    for (const route of other.routes) {
        route.fromArea = last - route.fromArea;
        route.toArea = last - route.toArea;
    }

    return other;
}

// The areas of makeExport under other surfaces: a floor of the world, a wall, a
// trigger under both, and triangles without area above them all.
function makeSurfacesExport() {
    const square = z => [0, 0, z, 0, 100, z, 100, 100, z, 100, 0, z];
    const NoAreaCorners = [0, 0, 90, 50, 50, 90, 100, 100, 90];
    const noArea = [12, 13, 14, 12, 12, 13, 14, 14, 14];
    return {
        ...makeExport(),
        vertices: [...square(0), ...square(40), ...square(-40), ...NoAreaCorners],
        groups: [
            { model: 0, class: 'worldspawn', origin: [0, 0, 0], triangles: [...facingUp(0), ...noArea] },
            { model: 1, class: 'func_wall', origin: [0, 0, 0], triangles: facingUp(4) },
            { model: 2, class: 'trigger_hurt', origin: [0, 0, 0], triangles: [...facingUp(8), ...noArea] },
        ],
    };
}

// A roof of four sides that lean against each other, off the axes so that places
// on its edges are rounded.
function makeRoofExport() {
    const corners = [[-71.3, -64.7, 3.1], [-58.9, 77.7, -6.3], [83.1, 61.9, 7.7], [66.7, -79.3, -2.9]];
    const top = [5.3, -3.7, 58.1];
    const triangles = corners.flatMap((corner, index) => [index, (index + 1) % corners.length, corners.length]);
    return {
        ...makeExport(),
        vertices: [...corners, top].flat(),
        groups: [{ model: 0, class: 'worldspawn', origin: [0, 0, 0], triangles }],
    };
}

// ---------------------------------------------------------------- checks

function testReading(html) {
    const page = openPage(html);
    const file = makeExport();
    check(page.checkRoutes(page.readNavigation(JSON.stringify(file))).length === 0, 'the self-check is quiet');
    const slower = makeExport();
    slower.links[0].s += 0.1;
    check(page.checkRoutes(page.readNavigation(JSON.stringify(slower))).length === 2,
        'the self-check names the routes over a link whose time was changed');

    const refused = (text, part) => {
        try {
            page.readNavigation(text);
        } catch (error) {
            return error.message.includes(part);
        }

        return false;
    };
    const damaged = change => {
        const other = makeExport();
        change(other);
        return JSON.stringify(other);
    };
    check(refused('x', 'not JSON'), 'a text that is not JSON is refused');
    check(refused('null', 'not a navigation export'), 'another document is refused');
    check(refused(damaged(other => { other.version = 2; }), 'version 2'), 'a newer version is refused');
    check(refused(damaged(other => { other.links[0].b = 4; }), 'a link'), 'a link to no area is refused');
    check(refused(damaged(other => { other.areas[0] = null; }), '"areas"'), 'an empty area is refused');
    check(refused(damaged(other => { delete other.stuck; }), '"stuck"'), 'a missing list is refused');
}

function testLadders(html) {
    const refuses = change => {
        const file = makeLadderExport();
        change(file);
        try {
            openPage(html).readNavigation(JSON.stringify(file));
        } catch (error) {
            return error.message.includes('damaged');
        }

        return false;
    };
    check(!refuses(() => {}), 'a file with ladders is read');
    check(refuses(file => { file.links[4].record = 2; }), 'a link on an unknown ladder is refused');
    check(refuses(file => { delete file.ladders; }), 'a link on a ladder of a file without ladders is refused');
    check(refuses(file => { file.ladders[0].front = 2; }), 'a ladder with an unknown side is refused');
    check(refuses(file => { delete file.ladders[0].maxs; }), 'a ladder without its box is refused');

    const page = openPage(html);
    page.openText(JSON.stringify(makeLadderExport()));
    page.select({ type: 'link', link: page.state.nav.links[4] });
    check(page.element('picked').text.includes('1, from 196 34 0 to 200 66 100, climbed on its west side'),
        'the panel names a link\'s ladder');
    page.state.nav.ladders[1].front = 0;
    page.select({ type: 'link', link: page.state.nav.links[4] });
    check(page.element('picked').text.includes('climbed on either side'), 'a ladder in the open has no side');
    page.select({ type: 'link', link: page.state.nav.links[0] });
    check(!page.element('picked').text.includes('Ladder'), 'other links have no ladder');
}

function testWays(html) {
    const refuses = change => {
        const file = makeWaysExport();
        change(file);
        try {
            openPage(html).readNavigation(JSON.stringify(file));
        } catch (error) {
            return error.message.includes('damaged');
        }

        return false;
    };
    check(!refuses(() => {}), 'a file with learned ways is read');
    check(refuses(file => { file.links[5].record = 3; }), 'a link over an unknown way is refused');
    check(refuses(file => { delete file.ways; }), 'a link over a way of a file without ways is refused');
    check(refuses(file => { file.links[4].record = 2; }), 'a ladder is not one of the ways');
    check(refuses(file => { delete file.ways[1].landing; }), 'a way without its landing is refused');
    check(refuses(file => { file.ways[1].speed = 'fast'; }), 'a way without its speed is refused');

    const page = openPage(html);
    const file = makeWaysExport();
    check(page.checkRoutes(page.readNavigation(JSON.stringify(file))).length === 0,
        'the page plans over a way as the library does');
    page.openText(JSON.stringify(file));
    page.select({ type: 'link', link: page.state.nav.links[5] });
    const text = page.element('picked').text;
    check(text.includes('Learned way') && text.includes('2, from 198 50 0 to 305 50 0 with a jump, ducking as it comes '
        + 'down, at 210 units a second or more, seen of 12 people'), 'the panel tells of a link\'s way');
    check(!text.includes('Ladder'), 'a way has no ladder');
}

function testLifts(html) {
    const refuses = change => {
        const file = makeLiftExport();
        change(file);
        try {
            openPage(html).readNavigation(JSON.stringify(file));
        } catch (error) {
            return error.message.includes('damaged');
        }

        return false;
    };
    check(!refuses(() => {}), 'a file with lifts is read');
    check(refuses(file => { file.links[4].record = 1; }), 'a ride on an unknown lift is refused');
    check(refuses(file => { delete file.movers; }), 'a ride of a file without lifts is refused');
    check(refuses(file => { file.links[4].wait = null; }), 'a ride with a wait that is no number is refused');
    check(refuses(file => { file.movers[0].stops.pop(); }), 'a lift with one stop is refused');
    check(refuses(file => { delete file.movers[0].stops[1].boardings; }), 'a stop without its places is refused');

    const wrongOf = change => {
        const file = makeLiftExport();
        change(file);
        const page = openPage(html);
        return page.checkRoutes(page.readNavigation(JSON.stringify(file)));
    };
    check(wrongOf(() => {}).length === 0, 'the page waits for a lift and keeps from under it as the library does');
    check(wrongOf(file => { file.links[4].wait = 0; }).length === 1, 'the wait for a lift counts');
    check(wrongOf(file => { delete file.links[2].shut; }).length === 1, 'the ground under a lift is closed');

    const page = openPage(html);
    page.openText(JSON.stringify(makeLiftExport()));
    page.select({ type: 'link', link: page.state.nav.links[4] });
    const text = page.element('picked').text;
    check(text.includes('Ride on a lift') && text.includes('*2, between 120 (no button, 0 places to get on) and 0 '
        + '(button *7, 1 place to get on), 5.25 s on its way') && text.includes('7.25 s for the lift'),
    'the panel tells of a ride\'s lift');
    check(!text.includes('Ladder'), 'a lift has no ladder');
    page.select({ type: 'link', link: page.state.nav.links[2] });
    check(page.element('picked').text.includes('the lift comes down there'), 'the panel says why a link is closed');
    page.select({ type: 'area', area: page.state.nav.areas[2] });
    check(page.element('picked').text.includes('pit under a lift'), 'the panel names a pit');
    page.select({ type: 'entity', group: page.state.nav.groups[2] });
    check(page.element('picked').text.includes('5.25 s on its way'), 'the panel names a brush that is a lift');
    check(page.state.layers.some(layer => layer.id === 'link.ride' && layer.count === 1), 'rides are a layer');
}

function testBreakables(html) {
    const wrongOf = change => {
        const file = makeBreakablesExport();
        change(file);
        const page = openPage(html);
        return page.checkRoutes(page.readNavigation(JSON.stringify(file)));
    };
    check(wrongOf(() => {}).length === 0, 'what stands in the way of links that follow each other is paid once');
    check(wrongOf(file => {
        file.links[0].breaks = [1];
        delete file.links[1].breaks;
    }).length === 1, 'a breakable that the link before does not name is paid again');
    check(wrongOf(file => {
        file.breakables[1].seconds = null;
        file.routes[0].cost = 0.18 + 0.5 + 0.36 + 20;
    }).length === 0, 'a link through what bots do not break is closed');

    const refuses = change => {
        try {
            wrongOf(change);
        } catch (error) {
            return error.message.includes('damaged');
        }

        return false;
    };
    check(refuses(file => { file.links[1].breaks = [3]; }), 'a link through an unknown breakable is refused');
    check(refuses(file => { delete file.breakables[0].seconds; }), 'a breakable without its seconds is refused');

    const page = openPage(html);
    page.openText(JSON.stringify(makeBreakablesExport()));
    const layerOf = id => page.state.layers.find(layer => layer.id === id);
    check(page.isOn('breaks') && layerOf('breaks').count === 2 && layerOf('link.walk').count === 3,
        'links through breakables are a layer of their own that is on');
    Object.assign(page.state, { start: { area: 0, at: [50, 50, 0] }, end: { area: 3, at: [350, 50, 0] } });
    page.planRoute();
    check(page.element('route').text.includes('*1 and *2'), 'the panel says what a route breaks');
    page.select({ type: 'link', link: page.state.nav.links[2] });
    check(page.element('picked').text.includes('*2, 50 health, counted as 4.00 s'),
        'the panel says what a link breaks');
    page.select({ type: 'area', area: page.state.nav.areas[2] });
    check(page.element('picked').text.includes('behind a breakable'), 'the panel names ground behind a breakable');
}

function testAddressEnds(html) {
    const sender = openPage(html);
    const file = makeExport();
    sender.openText(JSON.stringify(file));
    Object.assign(sender.state, { start: { area: 0, at: [10.5, 20.25, 0] }, end: { area: 2, at: [280, 90, -60] } });
    const hash = `#${sender.addressText()}`;

    const same = openPage(html, { hash });
    same.openText(JSON.stringify(file));
    check(same.state.start.area === 0 && same.state.end.area === 2, 'a reload keeps the ends of a route');
    check(same.state.start.at.join() === '10.5,20.25,0', 'a reload keeps the place of an end');
    const cost = same.state.route.way.cost;

    const other = openPage(html, { hash });
    other.openText(JSON.stringify(renumbered(file)));
    check(other.state.start.area === 3 && other.state.end.area === 1, 'an end is found in areas numbered anew');
    check(other.state.route.way !== null && other.state.route.way.cost === cost, 'its route takes as long');

    const without = makeExport();
    without.areas[0].lo[0] = -500;
    without.areas[0].hi[0] = -100;
    const gone = openPage(html, { hash });
    gone.openText(JSON.stringify(without));
    check(gone.state.start === null && gone.state.end !== null, 'an end whose ground is gone is dropped');

    sender.state.end = { area: 1, at: [98, 50, 40] };
    const spawn = openPage(html, { hash: `#${sender.addressText()}` });
    spawn.openText(JSON.stringify(file));
    check(spawn.state.end.area === 1, 'an end of an exported route keeps the area the library found');
}

function testAddressLayers(html) {
    const file = JSON.stringify(makeExport());
    const sender = openPage(html);
    sender.openText(file);
    const own = { 'link.walk': true, map: false, entities: false };
    const kept = { [sender.ChoicesKey]: JSON.stringify(own) };
    const alone = openPage(html, { kept });
    alone.openText(file);
    check(alone.isOn('link.walk') && !alone.isOn('entities'), 'a browser keeps its choice of layers');

    const reader = openPage(html, { hash: `#${sender.addressText()}`, kept });
    reader.openText(file);
    check(sender.state.layers.every(layer => sender.isOn(layer.id) === reader.isOn(layer.id)),
        'an address shows the layers its sender saw');
    reader.keepChoice('areas', false);
    check(JSON.stringify(JSON.parse(reader.storage.get(reader.ChoicesKey)))
        === JSON.stringify({ ...own, areas: false }), 'an address does not change the choices kept');

    const otherMap = openPage(html, { hash: `#${sender.addressText().replace('map=test', 'map=other')}`, kept });
    otherMap.openText(file);
    check(otherMap.isOn('link.walk'), 'the address of another map does not change the layers');
}

function testChoosing(html) {
    const page = openPage(html);
    page.openText(JSON.stringify(makeExport()));
    const { state } = page;
    const clickAt = (x, y) => {
        state.camera.target = [x, y, 0];
        page.choose('start');
        page.click(CanvasWidth / 2, CanvasHeight / 2);
        return state.start;
    };

    check(clickAt(250, 50)?.area === WaterArea && state.start.at[2] === -60, 'ground under water can be chosen');
    state.start = null;
    check(clickAt(350, 50) === null && state.choosing === 'start', 'a wall covers the ground below');
    check(page.element('route').text.includes('func_wall *2'), 'the panel says what covers it');
    check(clickAt(1000, 50) === null && page.element('route').text.includes('no area'),
        'the panel says that there is no area');
    state.choices.entities = false;
    check(clickAt(350, 50)?.area === WalledArea, 'without the wall the ground below can be chosen');
    check(!page.element('route').text.includes('covers'), 'and the panel says no more about it');
}

function testHits(html) {
    const page = openPage(html);
    page.openText(JSON.stringify(makeSurfacesExport()));
    const { state } = page;
    const Down = [0, 0, -1];
    const Up = [0, 0, 1];
    const show = (...ids) => {
        state.choices = Object.fromEntries(['map', 'entities', 'triggers', 'areas'].map(id => [id, ids.includes(id)]));
        Object.assign(state, { low: -100, high: 100, solid: 100 });
    };
    // What is hit, by its model, and how far away.
    const hit = (origin, direction, areasOnly) => {
        const found = page.hitSurface({ origin, direction }, areasOnly);
        return found === null ? 'nothing' : `${found.item.group?.model ?? found.item.type} after ${found.along}`;
    };

    show('map', 'entities', 'triggers');
    check(hit([30, 60, 200], Down) === '1 after 160', 'the nearest surface is hit');
    check(hit([30, 60, 20], Down) === 'map after 20', 'what is behind the eye is not hit');
    check(hit([30, 60, -10], Down) === '2 after 30', 'a trigger is hit from its front');
    check(hit([30, 60, -60], Up) === '2 after 20', 'and from its back');
    check(hit([30, 60, -10], Up) === 'nothing', 'the backs of the map and of a wall are not hit');
    check(hit([130, 60, 200], Down) === 'nothing' && hit([30, -1, 200], Down) === 'nothing'
        && hit([-1, 60, 200], Down) === 'nothing' && hit([30, 101, 200], Down) === 'nothing',
    'a ray beside the surfaces hits nothing');
    const slanted = page.hitSurface({ origin: [-10, 50, 80], direction: [0.6, 0, -0.8] });
    check(slanted.item.group.model === 1 && Math.abs(slanted.along - 50) < 1e-9
        && Math.hypot(slanted.at[0] - 20, slanted.at[1] - 50, slanted.at[2] - 40) < 1e-9,
    'a slanted ray hits where it meets the surface');
    check(hit([30, 60, 200], Down, true) === '1 after 160' && hit([30, 60, -10], Down, true) === 'nothing',
        'for choosing an area walls are hit and triggers are not');
    show('map');
    check(hit([30, 60, 200], Down) === 'map after 200', 'a layer that is off is not hit');
    state.solid = 0;
    check(hit([30, 60, 200], Down) === 'nothing', 'nor is a map that is not shown');

    show('map', 'entities', 'triggers');
    state.high = 39;
    check(hit([30, 60, 200], Down) === 'map after 200', 'what is above the heights shown is not hit');
    state.high = 40;
    check(hit([30, 60, 200], Down) === '1 after 160', 'what is at their upper end is');
    Object.assign(state, { low: 1, high: 39 });
    check(hit([30, 60, 200], Down) === 'nothing', 'what is below them is not hit');
    Object.assign(state, { low: 0, high: 39 });
    check(hit([30, 60, 200], Down) === 'map after 200', 'what is at their lower end is');

    show('map', 'entities', 'triggers');
    check(hit([50, 50, 200], Down) === '1 after 160', 'the edge between two triangles is hit');
    check(hit([0, 0, 200], Down) === '1 after 160' && hit([100, 40, 200], Down) === '1 after 160',
        'so are the corners and the outer edges');
    check(hit([-10, 50, 0], [1, 0, 0]) === 'nothing' && hit([-10, 50, -40], [1, 0, 0]) === 'nothing',
        'a ray along a surface does not hit it');
    // The triangles without area lie at 90, above all else.
    check(hit([25, 25, 200], Down) === '1 after 160' && hit([25, 25, 85], Up) === 'nothing'
        && hit([-10, -10, 90], [Math.SQRT1_2, Math.SQRT1_2, 0]) === 'nothing', 'a triangle without area is not hit');
}

// Rays at places on the edges that the sides of a roof have in common.
function testSharedEdges(html) {
    const page = openPage(html);
    page.openText(JSON.stringify(makeRoofExport()));
    const { state } = page;
    state.choices = { areas: false };
    Object.assign(state, { low: -100, high: 100 });
    const { corners } = state.nav.surfaces.map;
    const Eyes = [[3.7, 11.9, 311.3], [-41.3, 23.9, 207.1], [37.7, -29.3, 190.9]];
    const Steps = 500;
    const TriangleFloats = 9;
    const top = Array.from(corners.subarray(6, 9));
    let missed = 0;
    for (const eye of Eyes) {
        for (let first = 0; first < corners.length; first += TriangleFloats) {
            for (let step = 1; step < Steps; step++) {
                const aim = top.map((value, axis) => corners[first + axis]
                    + (value - corners[first + axis]) * step / Steps - eye[axis]);
                const away = Math.hypot(...aim);
                const hit = page.hitSurface({ origin: eye, direction: aim.map(value => value / away) });
                missed += hit === null || Math.abs(hit.along - away) > 1e-6 ? 1 : 0;
            }
        }
    }

    check(missed === 0, `a ray at an edge hits a triangle on one of its sides, but ${missed} did not`);
}

function testCounts(html) {
    const page = openPage(html);
    const place = { kind: 'stuck', from: [50, 50, 0], to: [250, 50, -60], detail: 'pushing' };
    page.openText(JSON.stringify({ ...makeExport(), stuck: [{ ...place, count: 1 }, { ...place, count: 14 }] }));
    const listed = page.element('list').text;
    check(listed.includes('1 time stuck: pushing') && listed.includes('14 times stuck: pushing'),
        'the list of places counts one and several');
    const [several, one] = page.state.nav.stuck.map(stuck => page.describe({ type: 'stuck', place: stuck }));
    check(one === 'Stuck 1 time: pushing' && several === 'Stuck 14 times: pushing',
        'so does the text under the pointer');
}

function testLandings(html) {
    const page = openPage(html);
    const place = { from: [50, 50, 0], to: [250, 50, -60] };
    const file = JSON.stringify({ ...makeExport(), stuck: [
        { ...place, kind: 'landed', count: 40, detail: 'jump', seconds: 0 },
        { ...place, kind: 'stuck', count: 3, detail: 'holds', seconds: 15.5 },
        { ...place, kind: 'failed', count: 2, detail: 'jump time: low 2', seconds: 30 },
        { ...place, kind: 'noway', count: 1, detail: 'lead', seconds: 0 },
    ] });
    page.openText(file);
    const kinds = places => Array.from(places, ({ kind }) => kind).join(' ');
    check(kinds(page.state.nav.landed) === 'landed', 'moves that landed are no trouble');
    check(kinds(page.state.nav.stuck) === 'stuck failed noway', 'places are sorted by count');
    check(!page.isOn('landed') && page.isOn('stuck'), 'moves that landed are not drawn at first');
    check(!page.element('list').text.includes('landed'), 'nor among the stuck places');
    page.drawFrames();
    page.keepChoice('landed', true);
    page.state.choices.landed = true;
    check(page.isOn('landed'), 'their layer can be shown');

    const press = (id, name) => {
        const button = page.element(id).children.find(child => child.text === name);
        check(button !== undefined, `there is a button ${name}`);
        button.listeners.get('click')();
    };
    check(page.element('order').hidden === false, 'the places can be sorted');
    press('order', 'Most seconds first');
    check(kinds(page.state.nav.stuck) === 'failed stuck noway', 'by the seconds lost there too');
    check(page.element('list').text.indexOf('2 times failed') < page.element('list').text.indexOf('3 times stuck'),
        'and the list follows');
    press('order', 'Most often first');
    check(kinds(page.state.nav.stuck) === 'stuck failed noway', 'and by count again');
    page.select({ type: 'stuck', place: page.state.nav.stuck[0] });
    check(page.element('picked').text.includes('Lost there'), 'the panel tells the seconds');
    press('tabs', 'Landed');
    check(page.element('list').text.includes('40 times landed: jump') && page.element('order').hidden === true,
        'moves that landed have a list of their own');

    // An older file has no seconds and no such places.
    page.openText(JSON.stringify({ ...makeExport(),
        stuck: [{ ...place, kind: 'stuck', count: 1, detail: 'pushing' }] }));
    check(page.state.nav.stuck[0].seconds === 0 && page.state.nav.landed.length === 0
        && page.element('order').hidden === true, 'an export without seconds opens');
    page.select({ type: 'stuck', place: page.state.nav.stuck[0] });
    check(!page.element('picked').text.includes('Lost there'), 'and shows none');
    let message = '';
    try {
        page.readNavigation(JSON.stringify({ ...makeExport(),
            stuck: [{ ...place, kind: 'stuck', count: 1, detail: '', seconds: 'x' }] }));
    } catch (error) {
        message = error.message;
    }

    check(message.includes('a stuck place is not valid'), 'seconds must be a number');
}

// An export with something for each program to draw.
function makeDrawnExport() {
    const place = { kind: 'stuck', from: [50, 50, 0], to: [250, 50, -60], count: 1, detail: 'pushing' };
    return JSON.stringify({ ...makeExport(), stuck: [place] });
}

function testPrograms(html) {
    const errorOf = (page, faults) => {
        try {
            openPage(page, { gl: new FakeWebGl(faults) });
        } catch (error) {
            return error.message;
        }

        return '';
    };
    const changed = (from, to) => {
        check(html.split(from).length === 2, `the page has one ${from}`);
        return html.replace(from, to);
    };
    const names = (message, ...parts) => parts.every(part => message.includes(part));
    check(names(errorOf(changed("'uNear', 'uDash']", "'uNear', 'uDash', 'uGone']")), '"ribbon"', 'uniform uGone'),
        'a missing uniform is named');
    check(names(errorOf(changed('uniform vec4 uColor;', '')), '"surface"', 'uniform uColor'),
        'so is one that the shader lost');
    check(names(errorOf(changed('aShape: 4,', 'aShape: 4, aGone: 1,')), '"ribbon"', 'attribute aGone'),
        'a missing attribute is named');
    const compileLog = text => (text.includes('gl_PointCoord') ? 'ERROR: 0:7: bad' : '');
    check(names(errorOf(html, { compileLog }), '"disc"', 'fragment shader', 'ERROR: 0:7: bad'),
        'an error in a shader comes with its program and the log');
    check(names(errorOf(html, { linkLog: 'too many varyings' }), '"surface"', 'link', 'too many varyings'),
        'an error in linking comes with its program and the log');

    const gl = new FakeWebGl();
    const page = openPage(html, { gl });
    check(gl.programs.size === 3 && gl.shaders.size === 0, 'shaders are given back once the programs are linked');
    page.openText(makeDrawnExport());
    page.drawFrames();
    check(gl.draws > 0, 'the page draws');
}

function testJumps(html) {
    const wrongOf = change => {
        const file = makeJumpsExport();
        change(file);
        const page = openPage(html);
        return page.checkRoutes(page.readNavigation(JSON.stringify(file)));
    };
    check(wrongOf(() => {}).length === 0, 'the page rests between jumps as the library does');
    check(wrongOf(file => { delete file.links[1].rest; }).length === 1, 'the rest before a jump counts');
    check(wrongOf(file => { delete file.links[0].flight; }).length === 1, 'nobody rests from a link without a jump');

    const page = openPage(html);
    const damaged = makeJumpsExport();
    damaged.links[1].rest = null;
    let refused = false;
    try {
        page.readNavigation(JSON.stringify(damaged));
    } catch (error) {
        refused = error.message.includes('damaged');
    }

    check(refused, 'a rest that is no number is refused');
    page.openText(JSON.stringify(makeJumpsExport()));
    page.select({ type: 'link', link: page.state.nav.links[1] });
    check(page.element('picked').text.includes('1.25 s after a jump before it'), 'the panel tells of a jump\'s rest');
}

// The context may go at any call. The page then waits for it without an error.
function testLostContext(html) {
    for (const losesAt of ['createProgram', 'createShader', 'compileShader', 'linkProgram', 'getProgramParameter',
        'getUniformLocation', 'getAttribLocation', 'deleteShader', 'useProgram']) {
        const gl = new FakeWebGl({ losesAt });
        const page = openPage(html, { gl });
        page.openText(makeDrawnExport());
        page.drawFrames();
        check(gl.lost, `the context is lost at ${losesAt}`);

        const { draws } = gl;
        gl.restore();
        page.element('canvas').listeners.get('webglcontextrestored')();
        page.drawFrames();
        check(gl.programs.size === 3 && gl.draws > draws, `the page draws again after a loss at ${losesAt}`);
    }
}

function testExports(html, paths) {
    for (const path of paths) {
        const page = openPage(html);
        const wrong = page.checkRoutes(page.readNavigation(fs.readFileSync(path, 'utf8')));
        check(wrong.length === 0, `${path}: ${wrong.join('; ')}`);
    }
}

if (process.argv.length < 3) {
    console.error('usage: node nav_viewer_tests.js <viewer.html> [export.nav.json]...');
    process.exit(2);
}

const html = fs.readFileSync(process.argv[2], 'utf8');
testReading(html);
testLadders(html);
testWays(html);
testLifts(html);
testBreakables(html);
testJumps(html);
testAddressEnds(html);
testAddressLayers(html);
testChoosing(html);
testHits(html);
testSharedEdges(html);
testCounts(html);
testLandings(html);
testPrograms(html);
testLostContext(html);
testExports(html, process.argv.slice(3));
if (failures > 0) {
    console.error(`${failures} navigation viewer check(s) failed`);
    process.exit(1);
}

console.log('navigation viewer: all checks passed');
