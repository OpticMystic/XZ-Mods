import assert from 'node:assert/strict';
import { createRequire } from 'node:module';

// Checks the Live stems page's view model (ui/live-stems.js): every server state has a line, the engine states say
// what to do, and nothing is promised that the status does not say. Run: node tools/verify_live_stems_page.mjs
globalThis.XZText = text => text;
globalThis.XZTemplate = (parts, ...values) => parts.map((part, i) => part + (i < values.length ? String(values[i]) : '')).join('');
const { liveStemsView, liveStemsPreset, liveStemsEngine } = createRequire(import.meta.url)('../ui/live-stems.js');

const deck = fields => ({ deck: 1, answering: true, loaded: false, key: 0, bound: false, in_ram: 0, needed: 0, track: null, ...fields });
const track = fields => ({ deck: 1, key: 7, state: 'separating', error: '', name: 'a.mp3', bundle: 'x', pages: 40, built: 10, speed: 12.34,
  cached: false, fetched: 0, size: 0, first_stems_s: 3.1, seconds: 5, ...fields });
const on = (decks, extra = {}) => ({ running: true, error: '', status: { running: true, name: 'XZ Mods Stems', device: 40, address: '192.168.1.5',
  control_port: 50123, search: 'off', search_note: '', note: '', units: [{ address: '192.168.1.20', answering: decks.some(d => d.answering), decks }],
  engine: { preset: 'fast', running: true, device: 'cuda' }, cache: { tracks: 3, bytes: 50 * 1048576, limit: 5120 * 1048576 }, ...extra } });

// Off (the default: it never starts by itself), stopped with a reason, and starting.
assert.deepEqual(liveStemsView(null), { running: false, status: 'Off', detail: '', decks: [], cache: '' });
let view = liveStemsView({ running: false, status: null, error: 'Set up the separation engine first.' });
assert.deepEqual([view.status, view.detail], ['Live stems stopped', 'Set up the separation engine first.']);
assert.equal(liveStemsView({ running: true, status: null, error: '' }).status, 'Starting…');

// On: the unit answering or not, and each deck's line. Track names are never shown.
view = liveStemsView(on([deck({ answering: false })]));
assert.equal(view.status, 'On. Looking for the XZ…');
assert.deepEqual(view.decks, ['Deck 1: no answer yet']);
view = liveStemsView(on([deck(), deck({ deck: 2, loaded: true, key: 9 })]));
assert.equal(view.status, 'On. The XZ is connected.');
assert.deepEqual(view.decks, ['Deck 1: waiting for a track without stems', 'Deck 2: waiting for a track without stems']);
assert.equal(view.cache, '3 tracks kept · 50 MB');
const line = fields => liveStemsView(on([deck({ loaded: true, key: 7, track: track(fields) })])).decks[0];
assert.equal(line({ state: 'library', pages: 0 }), 'Deck 1: reading the library on the USB');
assert.equal(line({ state: 'fetching', pages: 0, fetched: 250, size: 1000 }), 'Deck 1: copying the track from the XZ 25%');
assert.equal(line({ state: 'decoding', pages: 0 }), 'Deck 1: decoding');
assert.equal(line({}), 'Deck 1: separating · 25%');
assert.equal(line({ state: 'complete', built: 40, cached: true }), 'Deck 1: stems ready · 100%');
assert.equal(line({ state: 'failed', error: 'The track is not in the library your DJ software exported to the stick.', pages: 0, name: '' }),
  'Deck 1: not possible: The track is not in the library your DJ software exported to the stick.');
view = liveStemsView(on([deck({ loaded: true, bound: true, in_ram: 30, needed: 40, track: track({ state: 'complete', built: 40 }) })]));
assert.match(view.decks[0], /stems ready · 100% · 75% in the XZ's memory$/);
view = liveStemsView(on([], { units: [], search: 'unavailable' }));
assert.equal(view.status, 'On. Looking for the XZ…');
assert.match(view.detail, /Enter the XZ address instead/);

// The stems engine: checked, missing (asks before the download), ready, and a Mac that cannot separate.
assert.deepEqual(liveStemsEngine(null), { ready: false, setup: false, text: 'Checking this computer…' });
let engine = liveStemsEngine({ supported: true, installed: null, download: 3.8e9 });
assert.equal(engine.ready, false); assert.equal(engine.setup, true);
assert.match(engine.text, /one-time download of about 3\.8 GB, and nothing is downloaded until you confirm it\.$/);
assert.match(liveStemsEngine({ supported: true, installed: null, download: null }).text, /about 3\.8 GB/);
assert.deepEqual(liveStemsEngine({ supported: true, installed: 'fast' }), { ready: true, setup: false, text: '' });
engine = liveStemsEngine({ supported: false, installed: null });
assert.equal(engine.ready, false); assert.equal(engine.setup, false);
assert.match(engine.text, /needs a Windows PC or an Apple Silicon Mac/);

// Presets: what each can do here, said plainly when it cannot keep up.
const preset = fields => liveStemsPreset({ id: 'fast', name: 'Fast', installed: true, device: 'cuda', speed: 25, measured: true, ...fields });
assert.equal(preset({}), 'Fast: about 25 times playing speed on this computer.');
assert.match(preset({ device: 'cpu', speed: 1.2, measured: false }), /^Fast: too slow on this computer to keep up with playing\. Stems arrive late; the XZ plays the full track meanwhile\.$/);
assert.equal(preset({ installed: false }), 'Fast: not set up on this computer.');
console.log('live stems page view model: ok');
