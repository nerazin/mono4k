// SPDX-License-Identifier: GPL-3.0-only
// Run from the root with node host/m2k_web_test.cjs PATH (m2k_host --web-dense PATH).
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const wasm = fs.readFileSync('web/m2k.wasm');
const worklet = fs.readFileSync('web/worklet.js', 'utf8');

function storageTest() {
    const events = [];
    let Processor;
    const env = {
        WebAssembly, Uint8Array, Int16Array, currentTime: 0, sampleRate: 44100,
        AudioWorkletProcessor: class {
            constructor() { this.port = {postMessage: m => events.push(m)}; }
        },
        registerProcessor(_name, c) { Processor = c; }
    };
    vm.runInNewContext(worklet, env);
    const boot = store => {
        const node = new Processor();
        node.msg({t:'wasm', bytes:wasm, seed:100, store});
        node.x.w_skip_splash();
        node.x.w_frame(200);
        return node;
    };
    const node = boot(fs.readFileSync(process.argv[2])), x = node.x;
    const tap = b => { node.msg({t:'btn', b, d:1}); node.msg({t:'btn', b, d:0}); };
    const chord = b => {
        node.msg({t:'btn', b:5, d:1}); // GLO
        tap(b);
        node.msg({t:'btn', b:5, d:0});
    };
    const frame = () => {
        env.currentTime += .1;
        node.process([], [[new Float32Array(128), new Float32Array(128)]]);
        return events.findLast(e => e.t === 'frame');
    };
    assert.equal(x.w_cur_pattern(), 4);
    chord(11); // Copy, then paste into every other pattern.
    for (let n = 0; n < 64; n++) if (n !== 4) {
        node.msg({t:'pattern', n});
        env.currentTime += .2;
        x.w_frame(Math.floor(env.currentTime * 1000) + 200);
        chord(10);
        if ([43, 47, 63].includes(n)) {
            tap(7);
            const saved = frame().store;
            assert.ok(saved && saved.length > 0);
            assert.equal(new DataView(saved.buffer).getUint32(34, true), (n + 1) * 3632);
            node.msg({t:'pack', fm1:false, why:'file'});
            assert.deepEqual(events.at(-1).bytes, saved);
            assert.equal(boot(saved).x.w_cur_pattern(), n);
        }
    }
    // All four saved projects plus the live image at maximum density.
    for (let i = 0; i < x.w_projects(); i++) node.msg({t:'project', save:true, slot:i});
    const full = events.findLast(e => e.t === 'store').bytes;
    assert.ok(full.length > 5 * 64 * 3632);
    const copy = boot(full);
    copy.msg({t:'pack', why:'file'});
    assert.deepEqual(events.at(-1).bytes, full);
    copy.msg({t:'export', slot:3});
    const project = events.at(-1).bytes;
    assert.ok(project.length > 64 * 3632);
    copy.msg({t:'import', slot:3, bytes:project});
    assert.ok(events.findLast(e => e.t === 'imported').ok);
    assert.deepEqual(events.findLast(e => e.t === 'store').bytes, full);

    // Force each packer to fail. No autosave, download or device write may escape.
    node.x = {...x, w_dirty: () => 1, w_store_pack: () => 0, w_store_pack_as: () => 0, w_proj_export: () => 0};
    events.length = 0;
    assert.equal(frame().store, undefined);
    node.msg({t:'pack', why:'file'});
    node.msg({t:'pack', why:'send', fm1:true});
    node.msg({t:'project', save:true, slot:0});
    node.msg({t:'export', slot:0});
    node.msg({t:'import', slot:3, bytes:project});
    node.msg({t:'load', bytes:full, seed:100});
    assert.equal(events.filter(m => m.t === 'save-error').length, 7);
    assert.equal(events.findLast(e => e.t === 'loaded').ok, false);
    assert.ok(!events.some(m => m.bytes || m.store));
    console.log('Browser storage passed, 64 dense patterns in five images and failed saves rejected');
}
storageTest();

const moduleBinary = new WebAssembly.Module(wasm);
const text = (x, p) => {
    const m = new Uint8Array(x.memory.buffer);
    let s = '';
    while (m[p]) s += String.fromCharCode(m[p++]);
    return s;
};

function peak(x, blocks) {
    const pcm = new Int16Array(x.memory.buffer, x.w_audio(), 256);
    let level = 0;
    for (let b = 0; b < blocks; b++) {
        x.w_render(128);
        for (const sample of pcm) level = Math.max(level, Math.abs(sample));
    }
    return level;
}

function chorusTest() {
    const x = new WebAssembly.Instance(moduleBinary, {}).exports;
    x._initialize?.();
    const m = Array.from({length:x.w_machines()}, (_, i) => i)
        .find(i => text(x, x.w_mi(i, 0)) === 'FX-CHORS');
    assert.ok(m !== undefined);
    for (const mode of [null, 64, 106]) {
        for (const muted of [false, true]) {
            x.w_init(7919);
            x.w_skip_splash();
            if (mode !== null) x.w_setting(10, mode);
            assert.equal(x.w_audition(m), 1);
            if (muted) x.w_param(1, x.w_kcode(2, 1, 1), 0);
            x.w_hit();
            const p = peak(x, 512);
            assert.ok(muted ? p === 0 : p > 100, 'chorus preview must play T2 alone');
        }
    }
    console.log('Chorus audition passed in MM, HARD and SOFT');
}
chorusTest();

// Drive the actual editor and worklet handlers, with only the DOM,
// Web MIDI port and AudioContext supplied by the test.
class Target {
    constructor() { this.listeners = new Map(); this.dataset = {}; }
    addEventListener(type, cb) { this.listeners.set(type, cb); }
    fire(type, data) { return this.listeners.get(type)(data); }
    appendChild() {}
    setAttribute() {}
    getContext() {
        return {createImageData: (w,h) => ({data: new Uint8ClampedArray(w*h*4)}), putImageData() {}};
    }
}

async function editorTest() {
    const elements = new Map(), storage = new Map(), window = new Target();
    const get = name => {
        if (!elements.has(name)) elements.set(name, new Target());
        return elements.get(name);
    };
    let Processor, node;
    const wire = [], local = [];
    const output = {id:'test', name:'test', send: packet => wire.push(Array.from(packet))};
    const env = {
        window, console, WebAssembly, Uint8Array, Int16Array, currentTime: 0, sampleRate: 44100,
        AudioWorkletProcessor: class {
            constructor() {
                this.port = {postMessage: m => queueMicrotask(() => node.port.onmessage({data:m}))};
            }
        },
        registerProcessor(_name, c) { Processor = c; },
        AudioContext: class {
            constructor() { this.audioWorklet = {addModule: async () => {}}; }
            async resume() {}
        },
        AudioWorkletNode: class {
            constructor() {
                node = this;
                this.core = new Processor();
                this.port = {postMessage: m => {
                    if (m.t === 'midi') local.push([m.s, m.a, m.b]);
                    this.core.msg(m);
                }};
            }
            connect() {}
        },
        document: {getElementById:get, createElement:() => new Target()},
        getComputedStyle: () => ({getPropertyValue: () => ''}),
        fetch: async () => ({arrayBuffer: async () => wasm}),
        localStorage: {getItem: k => storage.get(k) || null, setItem: (k,v) => storage.set(k,v)},
        btoa: s => Buffer.from(s, 'latin1').toString('base64'),
        atob: s => Buffer.from(s, 'base64').toString('latin1'),
        navigator: {requestMIDIAccess: async () => ({outputs:new Map([['test',output]])})},
        setTimeout, clearTimeout
    };
    vm.createContext(env);
    vm.runInContext(worklet, env);
    vm.runInContext(fs.readFileSync('web/editor.js','utf8'), env);
    const settle = () => new Promise(resolve => setImmediate(resolve));
    await get('ed-go').fire('click');
    await settle();
    const x = node.core.x;
    x.w_skip_splash();
    const key = {code:'KeyZ', target:{}, preventDefault() {}};
    const track = t => get('ed-tracks').fire('click', {target:{closest: () => ({dataset:{t}})}});
    const route = value => get('ed-midi').fire('change', {target:{value}});
    await get('ed-midi').fire('focus');
    route('test');
    window.fire('keydown', key);
    track(1);
    route('');
    window.fire('keyup', key);
    assert.deepEqual(local, [[0x90,48,100], [0x80,48,0]]);
    assert.deepEqual(wire, local);
    route('test');
    x.w_setting(1, 8);  // CHAN 2, T2 uses channel 3.
    x.w_param(0, x.w_kcode(2, 1, 1), 0);
    x.w_param(1, x.w_kcode(2, 1, 1), 127);
    node.core.kit();
    await settle();
    window.fire('keydown', key);
    assert.ok(peak(x, 70) > 0);
    window.fire('blur');
    assert.deepEqual(local.slice(-2), [[0x92,48,100], [0x82,48,0]]);
    assert.deepEqual(wire, local);

    const slider = (code, value) => get('ed-pages').fire('input', {
        target:{dataset:{code, ch:x.w_kchoices(1, code)}, value}
    });
    for (let l = 0; l < 3; l++) {
        const speed = x.w_kcode(5, l, 2), mult = x.w_kcode(5, l+3, 2);
        slider(mult, 0);
        slider(speed, 64);
        const first = get('o'+speed).textContent;
        assert.equal(first, text(x, x.w_fmt(1, speed, 64)));
        slider(mult, 5); // No second touch of the speed slider.
        const last = get('o'+speed).textContent;
        assert.equal(last, text(x, x.w_fmt(1, speed, 64)));
        assert.notEqual(first, last);
        assert.equal(wire.at(-1)[0], 0xb2);
    }
    x.w_setting(1, 127);
    node.core.kit();
    await settle();
    window.fire('keydown', key);
    window.fire('keyup', key);
    assert.deepEqual(local.slice(-2), [[0x90,48,100], [0x80,48,0]]);
    const store = 'mono2k.store.v2';
    storage.set(store, 'previous');
    node.port.onmessage({data:{t:'store',bytes:new Uint8Array()}});
    node.port.onmessage({data:{t:'packed',why:'file',bytes:new Uint8Array()}});
    assert.equal(storage.get(store), 'previous');
    assert.match(get('ed-status').textContent, /failed/i);
    console.log('Editor routing, port changes, CHAN wrap, LFO labels and empty snapshots passed');
}
editorTest().catch(e => { console.error(e); process.exitCode = 1; });
