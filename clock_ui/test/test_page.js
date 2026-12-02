/* Host test for v2.2 (item 3) web upload page -- node, no browser.
 * Loads the REAL www/index.html <script> in a vm context with minimal
 * DOM stubs (elements, canvas 2d context, fetch, Image, URL), picks a
 * fake image, then drives the stage pointer handlers with synthetic
 * events and asserts on what the page draws (the canvas stub records
 * every fillRect/strokeRect/translate, so the crop box, the anchor
 * size and the pan offset are all observable). Checks:
 *  - the page loads without throwing (syntax + top-level wiring)
 *  - four 28x28 corner anchors are drawn (was: two 12x12)
 *  - SE resize shrinks the box; NE resize grows it with the left and
 *    bottom edges fixed; SW resize grows it with the right and top
 *    edges fixed (new corners in v2.2)
 *  - a pointerdown 30 canvas px from a corner (outside the old +/-16
 *    hit box, inside the new +/-36) still starts a resize, not a
 *    move/pan -- the reported "dragging an anchor becomes dragging
 *    the image" bug
 *  - anchors win over move/pan when the point is on a corner
 *  - a drag inside the box moves it; a drag outside pans the image
 *  - layout audit (static, on the HTML/CSS): viewport meta present,
 *    no nowrap on the long note, range inputs can shrink, body has
 *    overflow-x:hidden, no fixed px width wider than a phone viewport
 * v2.3 (orientation): the 横屏/竖屏 selector switches the canvas to
 * 480x800, the stage aspect-ratio, the 3:5 crop note + crop math, the
 * upload URL (/upload?orient=v) and POSTs /orient on a local switch;
 * a /status orient change (the toast's dropdown) syncs the page back
 * through the real pollOrient() path. The stub fetch models the server
 * statefully: POST /orient flips what /status reports.
 * v2.4 (crop): the export must come from a clean temp canvas (never
 * the display canvas that carries the overlay -- the anchors used to
 * be baked into the upload), the crop UI is hidden after a successful
 * upload and re-shown by the next edit, and the crop must survive
 * repeated unchanged /status polls (the old setOrient reset it every
 * 3s). Offscreen canvases get per-canvas contexts so the export path
 * is observable.
 * v2.6 (page fullness + API Key): with no image picked the stage shows
 * the board's current wallpaper (dimmed, /wallpaper.png) instead of a
 * big empty black box, and hides it once an image is picked; the
 * orientation note sits outside its flex row (it used to be squeezed
 * into a 1-char-wide column on a phone -- IMG_4445) and .row wraps;
 * the API Key input is type=password and the save flow POSTs
 * api_key=... to /apikey, shows 已保存, clears the input, and never
 * puts the key value in the status line.
 * v2.12.1 (pan/zoom): with a full-frame crop, dragging inside the box
 * pans the image (before: 'move' on an immovable box, so a long image
 * could not be dragged at all); the zoom slider goes down to 25%
 * (was min 100%), and the drawn image shrinks accordingly; zoom is
 * restored to 100% and the image recentered afterwards so later drag
 * tests start clean.
 * Run: node test/test_page.js   (from the tree root)
 * Exit 0 = all checks pass. */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

let failures = 0;
function check(cond, msg) {
  if (cond) console.log('PASS: ' + msg);
  else { console.log('FAIL: ' + msg); failures++; }
}

const html = fs.readFileSync(path.join(__dirname, '..', 'www', 'index.html'), 'utf8');
const m = html.match(/<script>([\s\S]*?)<\/script>/);
if (!m) { console.log('FAIL: no <script> block found'); process.exit(1); }
const script = m[1];

/* --- minimal DOM stubs --- */
function makeEl(id) {
  const el = {
    id,
    handlers: {},
    style: {},
    textContent: '',
    className: '',
    value: '',
    disabled: false,
    files: [],
    src: '',
    addEventListener(type, fn) { (this.handlers[type] = this.handlers[type] || []).push(fn); },
    fire(type, ev) { (this.handlers[type] || []).forEach((fn) => fn(ev)); },
    appendChild() {},
    setPointerCapture() {},
    getBoundingClientRect() { return { left: 0, top: 0, width: 328, height: 196.8, right: 328, bottom: 196.8 }; },
    /* v2.4: each element gets its own 2d context on first use, so the
     * upload's offscreen canvases (tmp/off) record separately from the
     * display canvas. cvEl overrides this below to keep the shared
     * ctxStub the existing helpers read. */
    getContext() { if (!this._ctx) this._ctx = makeCtx(); return this._ctx; },
    toBlob(cb) { cb(new FakeBlob([])); },
  };
  return el;
}

const strokes = [];   /* {x,y,w,h,style} */
const fills = [];     /* {x,y,w,h,style} */
const translates = []; /* {x,y} */
const drawImages = []; /* {src,args} on the display canvas */
const ctxStub = {
  fillStyle: '', strokeStyle: '', lineWidth: 1,
  fillRect(x, y, w, h) { fills.push({ x, y, w, h, style: this.fillStyle }); },
  strokeRect(x, y, w, h) { strokes.push({ x, y, w, h, style: this.strokeStyle }); },
  save() {}, restore() {},
  translate(x, y) { translates.push({ x, y }); },
  rotate() {}, drawImage(src, ...a) { drawImages.push({ src, args: a }); },
  getImageData() { return { data: new Uint8ClampedArray(4) }; },
};
/* v2.4: per-canvas context for offscreen canvases -- same recording
 * shape as ctxStub, but instance-local arrays. */
function makeCtx() {
  return {
    fillStyle: '', strokeStyle: '', lineWidth: 1,
    fills: [], strokes: [], translates: [], drawImages: [],
    fillRect(x, y, w, h) { this.fills.push({ x, y, w, h, style: this.fillStyle }); },
    strokeRect(x, y, w, h) { this.strokes.push({ x, y, w, h, style: this.strokeStyle }); },
    save() {}, restore() {},
    translate(x, y) { this.translates.push({ x, y }); },
    rotate() {}, drawImage(src, ...a) { this.drawImages.push({ src, args: a }); },
    getImageData() { return { data: new Uint8ClampedArray(4) }; },
  };
}
/* v2.3: offscreen-canvas stubs for the upload path (document.createElement
 * returns makeEl, so every element gets getContext/toBlob -- harmless). */
class FakeFormData { constructor() { this.fields = {}; } append(k, v, fn) { this.fields[k] = { v, fn }; } }
class FakeBlob { constructor(parts, opts) { this.parts = parts; this.type = (opts && opts.type) || ''; } }
const cvEl = makeEl('cv');
cvEl.width = 800; cvEl.height = 480;
cvEl.getContext = () => ctxStub;

const els = {};
function getEl(id) {
  if (!els[id]) els[id] = (id === 'cv') ? cvEl : makeEl(id);
  return els[id];
}
/* v2.4: every element the page creates, in order (the upload's tmp/off
 * canvases are found here). */
const createdEls = [];
const documentStub = {
  getElementById: (id) => getEl(id),
  createElement: (tag) => { const el = makeEl(tag); createdEls.push(el); return el; },
};

class FakeImage {
  constructor() { this.width = 1200; this.height = 800; this._src = ''; }
  set src(v) { this._src = v; if (this.onload) this.onload(); }
  get src() { return this._src; }
}

/* v2.3: the stub server models /status + /orient statefully -- POST
 * /orient flips what /status reports, like the real server rewriting
 * ui.conf. Every call is recorded for the upload/orient assertions. */
let statusOrient = 'h';
/* v2.6: the stub also models has_wallpaper / has_apikey in /status.
 * statusHasWallpaper starts true so the load-time refreshCurrent()
 * exercises the "stage shows the current wallpaper by default" path. */
let statusHasWallpaper = true;
let statusHasApiKey = false;
/* v2.11: the stub also models has_weatherkey in /status. */
let statusHasWeatherKey = false;
const fetchCalls = [];
async function stubFetch(url, opts) {
  const u = String(url);
  const method = (opts && opts.method) || 'GET';
  const body = (opts && opts.body) || null;
  fetchCalls.push({ url: u, method, body });
  if (u.startsWith('/orient') && method === 'POST') {
    const m = String(body || '').match(/orient=([hv])/);
    if (m) statusOrient = m[1];
    return { ok: true, status: 200, text: async () => '{"ok":true}', json: async () => ({ ok: true }) };
  }
  /* v2.6: POST /apikey -- a non-empty api_key=... flips has_apikey
   * (the real server writes /data/chat.conf); an empty key is a 400. */
  if (u.startsWith('/apikey') && method === 'POST') {
    const m = String(body || '').match(/api_key=([^&]*)/);
    const key = m ? decodeURIComponent(m[1]).trim() : '';
    if (!key)
      return { ok: false, status: 400, text: async () => '{"ok":false,"err":"api_key must not be empty"}', json: async () => ({ ok: false }) };
    statusHasApiKey = true;
    return { ok: true, status: 200, text: async () => '{"ok":true}', json: async () => ({ ok: true }) };
  }
  /* v2.11: POST /weatherkey -- mirror of /apikey: a non-empty
   * api_key=<redacted> flips has_weatherkey (the real server writes
   * /data/weather.conf); an empty key is a 400. */
  if (u.startsWith('/weatherkey') && method === 'POST') {
    const m = String(body || '').match(/api_key=([^&]*)/);
    const key = m ? decodeURIComponent(m[1]).trim() : '';
    if (!key)
      return { ok: false, status: 400, text: async () => '{"ok":false,"err":"api_key must not be empty"}', json: async () => ({ ok: false }) };
    statusHasWeatherKey = true;
    return { ok: true, status: 200, text: async () => '{"ok":true}', json: async () => ({ ok: true }) };
  }
  if (u.startsWith('/status'))
    return { ok: true, status: 200, text: async () => '', json: async () => ({ orient: statusOrient, has_wallpaper: statusHasWallpaper, size: 1536000, mtime: 1700000000, has_h: true, has_v: false, has_apikey: statusHasApiKey, has_weatherkey: statusHasWeatherKey }) };
  if (u.startsWith('/upload'))
    return { ok: true, status: 200, text: async () => '{"ok":true,"size":1536000}', json: async () => ({ ok: true }) };
  return { ok: false, status: 404, text: async () => '', json: async () => ({}) };
}

const context = {
  console,
  document: documentStub,
  Image: FakeImage,
  URL: { createObjectURL: () => 'blob:x', revokeObjectURL: () => {} },
  fetch: stubFetch,
  FormData: FakeFormData,
  Blob: FakeBlob,
  confirm: () => false,
  alert: () => {},
  setTimeout, clearTimeout,
};
vm.createContext(context);

async function main() {
  vm.runInContext(script, context, { filename: 'index.html <script>' });
  /* let the load-time refreshCurrent()/refreshShots() promises settle */
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  check(true, 'page script loads and runs without throwing');

  /* --- v2.6 (item 1a): with no image picked, the stage shows the board's
   * current wallpaper (dimmed) instead of a big empty black box. The stub
   * /status reports has_wallpaper=true at load, like a board that already
   * has a wallpaper. --- */
  const stageBg = getEl('stageBg');
  check(stageBg.style.display === 'block',
    'stage shows the current wallpaper by default (no image picked), got display=' + stageBg.style.display);
  check(String(stageBg.src || '').indexOf('/wallpaper.png') === 0,
    'stage background loads from /wallpaper.png, got ' + stageBg.src);
  check(getEl('stageHint').style.display !== 'none',
    'the "先选一张图" hint stays visible over the stage background');
  check(getEl('apiKeyState').textContent === '未设置',
    'API Key state shows 未设置 before any key is saved, got ' + getEl('apiKeyState').textContent);

  /* --- pick an image --- */
  const pick = getEl('pick');
  pick.files = [{ name: 'test.jpg' }];
  pick.fire('change', {});
  check(getEl('btnUpload').disabled === false, 'image loads, upload enables');
  check(getEl('stageBg').style.display === 'none',
    'stage background hides once an image is picked, got display=' + getEl('stageBg').style.display);

  /* observable state via the canvas stub */
  function cropBox() {
    for (let i = strokes.length - 1; i >= 0; i--)
      if (strokes[i].style === '#4ade80') return strokes[i];
    return null;
  }
  function anchors() {
    return fills.filter((f) => f.style === '#4ade80');
  }
  function pan() {
    const t = translates[translates.length - 1];
    return t ? { ox: t.x - 400, oy: t.y - 240 } : null;
  }
  /* canvas -> client coords for the stubbed 328px-wide stage */
  const cx = (x) => (x / 800) * 328;
  const cy = (y) => (y / 480) * 196.8;
  function pointerDown(xCanvas, yCanvas) {
    getEl('stage').fire('pointerdown', {
      clientX: cx(xCanvas), clientY: cy(yCanvas), pointerId: 1,
      preventDefault() {},
    });
  }
  function pointerMove(xCanvas, yCanvas) {
    getEl('stage').fire('pointermove', {
      clientX: cx(xCanvas), clientY: cy(yCanvas), pointerId: 1,
      preventDefault() {},
    });
  }
  function pointerUp() {
    getEl('stage').fire('pointerup', {});
  }
  function drag(x0, y0, x1, y1) {
    pointerDown(x0, y0);
    pointerMove((x0 + x1) / 2, (y0 + y1) / 2);
    pointerMove(x1, y1);
    pointerUp();
  }
  const approx = (a, b, tol) => Math.abs(a - b) <= (tol || 1);

  /* --- anchors: four 28x28 handles on the full box --- */
  let box = cropBox();
  check(box && box.x === 0 && box.y === 0 && box.w === 800 && box.h === 480,
    'initial crop is the full frame (0,0,800,480)');
  let an = anchors();
  check(an.length === 4, 'four anchors drawn (was two), got ' + an.length);
  check(an.every((a) => a.w === 28 && a.h === 28),
    'anchors are 28x28 canvas px (was 12x12)');

  /* --- v2.12.1: full-frame crop -- dragging inside pans the image ---
   * 选完一张长图后裁剪框默认就是满幅，占满整个舞台；框内拖动以前是
   * 'move'，但满幅框移不动（clampCrop 会 clamp 回去），等于图片哪里都拖不动。
   * 现在满幅时框内拖动改为平移图片。往左上拖，oy 应从 0 移到约 -26.6
   *（假图 1200x800，cover 后 800x533，竖向可移 ±26.6）。 */
  const pFullBefore = pan();
  drag(400, 240, 350, 200);
  const boxFull = cropBox(), pFullAfter = pan();
  check(boxFull && boxFull.x === 0 && boxFull.y === 0 && boxFull.w === 800 && boxFull.h === 480,
    'full-frame crop: drag inside leaves the crop box full-frame');
  check(pFullAfter && pFullBefore && Math.abs(pFullAfter.oy - pFullBefore.oy) > 5,
    'full-frame crop: drag inside pans the image (oy moved from ' +
    (pFullBefore && pFullBefore.oy) + ' to ' + (pFullAfter && pFullAfter.oy) + ')');

  /* --- v2.12.1: zoom goes down to 25% (was min 100%) --- */
  check(/id="zoom"[^>]*min="25"/.test(html),
    'zoom slider min is 25% (was 100%)');
  const zoomEl = getEl('zoom');
  zoomEl.value = '25';
  zoomEl.fire('input', {});
  check(getEl('zoomVal').textContent === '25%',
    'zoom label shows 25%, got ' + getEl('zoomVal').textContent);
  const di = drawImages[drawImages.length - 1];
  check(di && Math.abs(di.args[2] - 200) <= 2,
    'zoom 25% draws the image at ~200px wide (was 800 at 100%), got ' + (di && di.args[2]));
  /* restore: zoom 100% + recenter, so the drag tests below start clean */
  zoomEl.value = '100';
  zoomEl.fire('input', {});
  getEl('btnCenter').fire('click', {});

  /* --- SE resize: drag the SE corner inwards --- */
  drag(780, 460, 610, 366);
  box = cropBox();
  check(box && approx(box.w, 630, 2) && box.x === 0 && box.y === 0,
    'SE resize shrinks the box (w 800 -> ~630, origin fixed), got w=' + (box && box.w));

  /* --- move: drag inside the box (away from any corner) --- */
  drag(300, 180, 400, 280);
  box = cropBox();
  check(box && approx(box.w, 630, 2) && approx(box.x, 100, 2) && approx(box.y, 100, 2),
    'drag inside the box moves it (x,y 0,0 -> ~100,100, w unchanged), got (' +
    (box && box.x) + ',' + (box && box.y) + ',' + (box && box.w) + ')');

  /* --- NE resize: drag the NE corner right; left + bottom edges fixed --- */
  /* box is now ~(100,100,630,378): NE corner at (730,100) */
  drag(710, 120, 760, 120);
  box = cropBox();
  check(box && approx(box.w, 680, 2) && approx(box.x, 100, 2) &&
    approx(box.y + box.h, 478, 2),
    'NE resize grows the box (w ~630 -> ~680) with left and bottom edges fixed, got (' +
    (box && box.x) + ',' + (box && box.y) + ',' + (box && box.w) + ',' + (box && box.h) + ')');

  /* --- SW resize: drag the SW corner left; right + top edges fixed --- */
  /* box is now ~(100,~70,680,408): SW corner at (100,~478).
   * NOTE: growing the box also grows its height (5:3), so at y=70 the
   * taller box would run past the canvas bottom -- clampCrop() pulls
   * it up to y = H - h. The top is "fixed unless the box no longer
   * fits", which is the clamp's contract, not a resize bug. */
  box = cropBox();
  const rightBefore = box.x + box.w, topBefore = box.y;
  drag(120, 460, 70, 460);
  box = cropBox();
  check(box && approx(box.w, 730, 2) && approx(box.x + box.w, rightBefore, 2) &&
    approx(box.y, Math.min(topBefore, 480 - box.h), 2),
    'SW resize grows the box (w ~680 -> ~730) with the right edge fixed and the top clamped to fit, got (' +
    (box && box.x) + ',' + (box && box.y) + ',' + (box && box.w) + ')');

  /* --- hit slop: 30 canvas px from a corner is still a resize --- */
  /* box is now ~(50,42,730,438): NW corner at (50,42). The point
   * (80,70) is 30px right and 28px below it -- outside the OLD +/-16
   * hit box, inside the new +/-36. Dragging it down-right shrinks. */
  box = cropBox();
  const wBefore = box.w;
  drag(80, 70, 110, 100);
  box = cropBox();
  check(box && box.w < wBefore - 20,
    'pointerdown ~30 canvas px from the NW corner still resizes (w ' +
    wBefore + ' -> ' + (box && box.w) + '), not a move/pan');

  /* --- anchor wins over move: a point on a corner is a resize even
   * though it is also inside the box --- */
  box = cropBox();
  const wBefore2 = box.w, xBefore2 = box.x;
  drag(box.x + 5, box.y + 5, box.x + 55, box.y + 5);  /* SE-wards from the NW corner */
  box = cropBox();
  check(box && box.w < wBefore2 - 20 && approx(box.x + box.w, xBefore2 + wBefore2, 2),
    'drag starting on the NW corner resizes (SE corner stays), not a move');

  /* --- pan: a drag outside the box moves the image, not the crop --- */
  box = cropBox();
  const pBefore = pan();
  /* start above the box (y < box.y) and drag down-right */
  drag(400, Math.max(0, box.y - 30), 450, Math.max(0, box.y - 30) + 40);
  const boxAfter = cropBox(), pAfter = pan();
  check(boxAfter && approx(boxAfter.x, box.x, 1) && approx(boxAfter.w, box.w, 1),
    'drag outside the box leaves the crop box unchanged');
  check(pAfter && pBefore && (Math.abs(pAfter.ox - pBefore.ox) > 5 || Math.abs(pAfter.oy - pBefore.oy) > 5),
    'drag outside the box pans the image (offset moved from ' +
    (pBefore && pBefore.ox) + ',' + (pBefore && pBefore.oy) + ' to ' +
    (pAfter && pAfter.ox) + ',' + (pAfter && pAfter.oy) + ')');

  /* --- v2.4 (item 1a): the upload must not bake the anchors in --- */
  /* Root cause (verified in the page source): draw() painted the image
   * + dim mask + four 28px anchors onto the SAME canvas, and the upload
   * copied the crop straight out of that canvas -- with a full-frame
   * crop the anchors sat exactly at the image corners, so the board
   * showed them at its four screen corners. The fix renders the image
   * onto a clean temp canvas (drawImageOnly) and crops from there.
   * The crop is currently the adjusted box from the drags above. */
  const boxBeforeUpload = cropBox();
  const fillsBefore = fills.length, strokesBefore = strokes.length;
  const canvasesBefore = createdEls.filter((e) => e.id === 'canvas').length;
  getEl('btnUpload').fire('click', {});
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  const upCallH = fetchCalls.find((c) => String(c.url).startsWith('/upload'));
  check(!!upCallH && upCallH.url === '/upload?orient=h',
    'upload POSTs to /upload?orient=h in landscape, got ' + (upCallH && upCallH.url));
  const newCanvases = createdEls.filter((e) => e.id === 'canvas').slice(canvasesBefore);
  check(newCanvases.length === 2,
    'upload creates exactly two offscreen canvases (tmp + off), got ' + newCanvases.length);
  const tmpCv = newCanvases[0], offCv = newCanvases[1];
  const offDraws = (offCv && offCv._ctx) ? offCv._ctx.drawImages : [];
  check(offDraws.length === 1 && offDraws[0].src === tmpCv,
    'export copies from the clean temp canvas, not the display canvas');
  check(offDraws.length === 1 && approx(offDraws[0].args[0], boxBeforeUpload.x, 2) &&
    approx(offDraws[0].args[1], boxBeforeUpload.y, 2) &&
    approx(offDraws[0].args[2], boxBeforeUpload.w, 2) &&
    approx(offDraws[0].args[3], boxBeforeUpload.h, 2),
    'export crops the adjusted box (x,y,w,h), got ' + (offDraws[0] && offDraws[0].args.join(',')) +
    ' vs box (' + boxBeforeUpload.x + ',' + boxBeforeUpload.y + ',' +
    boxBeforeUpload.w + ',' + boxBeforeUpload.h + ')');
  const allExportDraws = ((tmpCv && tmpCv._ctx) ? tmpCv._ctx.drawImages : []).concat(offDraws);
  check(!allExportDraws.some((d) => d.src === cvEl),
    'no export drawImage reads the display canvas (the one carrying the overlay)');
  const greenOnTmp = ((tmpCv && tmpCv._ctx) ? tmpCv._ctx.fills : []).filter((f) => f.style === '#4ade80');
  check(greenOnTmp.length === 0,
    'temp canvas has no anchor-green fills, got ' + greenOnTmp.length);
  check(((offCv && offCv._ctx) ? offCv._ctx.fills : []).length === 0,
    'export canvas has no fills at all (only the cropped image copy)');
  /* after a successful upload the crop UI is hidden on the stage */
  const newFills = fills.slice(fillsBefore);
  const newStrokes = strokes.slice(strokesBefore);
  check(!newFills.some((f) => f.style === '#4ade80') && !newStrokes.some((s) => s.style === '#4ade80'),
    'after a successful upload, no anchor marks are drawn on the stage any more');

  /* --- v2.3 orientation --- */
  check(getEl('btnOrientH') && getEl('btnOrientV'), 'orientation buttons exist (横屏/竖屏)');
  /* the stub does not apply HTML class attributes, so drive one click
   * first -- setOrient() writes the classes itself. */
  getEl('btnOrientH').fire('click', {});
  check(getEl('btnOrientH').className.indexOf('on') >= 0 &&
    getEl('btnOrientV').className.indexOf('on') < 0,
    'landscape button is active by default');
  /* switch to portrait via the button */
  getEl('btnOrientV').fire('click', {});
  check(cvEl.width === 480 && cvEl.height === 800,
    'portrait: canvas is 480x800, got ' + cvEl.width + 'x' + cvEl.height);
  check(getEl('stage').style.aspectRatio === '480 / 800',
    'portrait: stage aspect-ratio is 480 / 800, got ' + getEl('stage').style.aspectRatio);
  check(getEl('cropNote').textContent.indexOf('3:5') >= 0,
    'portrait: crop note says 3:5');
  check(getEl('pageSub').textContent.indexOf('480 × 800') === 0,
    'portrait: subtitle says 480 × 800');
  check(getEl('btnOrientV').className.indexOf('on') >= 0 &&
    getEl('btnOrientH').className.indexOf('on') < 0,
    'portrait button is active after the switch');
  box = cropBox();
  check(box && box.x === 0 && box.y === 0 && box.w === 480 && box.h === 800,
    'portrait: crop resets to the full 480x800 frame, got (' +
    (box && box.x) + ',' + (box && box.y) + ',' + (box && box.w) + ',' + (box && box.h) + ')');
  /* the local click POSTed /orient (the stub server flips its /status
   * state on it, like the real server rewriting ui.conf) -- the LAST
   * /orient call is the portrait switch (the earlier one is the
   * landscape click above that sets the button classes). */
  const orientCalls = fetchCalls.filter((c) => String(c.url).startsWith('/orient'));
  const orientCall = orientCalls[orientCalls.length - 1];
  check(!!orientCall && orientCall.method === 'POST' && orientCall.body === 'orient=v',
    'local switch POSTs orient=v to /orient, got ' +
    (orientCall && orientCall.method + ' ' + orientCall.url + ' ' + orientCall.body));
  /* let the fire-and-forget refreshCurrent() from the switch settle:
   * /status now says 'v', so it must NOT switch the page back. */
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  check(cvEl.width === 480, 'after the switch, the /status round-trip keeps portrait (no flip-back)');

  /* --- 3:5 crop math in portrait --- */
  /* canvas -> client coords for the stubbed 328px-wide stage, portrait dims */
  const pcx = (x) => (x / 480) * 328;
  const pcy = (y) => (y / 800) * 196.8;
  function pdrag(x0, y0, x1, y1) {
    getEl('stage').fire('pointerdown', { clientX: pcx(x0), clientY: pcy(y0), pointerId: 1, preventDefault() {} });
    getEl('stage').fire('pointermove', { clientX: pcx((x0 + x1) / 2), clientY: pcy((y0 + y1) / 2), pointerId: 1, preventDefault() {} });
    getEl('stage').fire('pointermove', { clientX: pcx(x1), clientY: pcy(y1), pointerId: 1, preventDefault() {} });
    getEl('stage').fire('pointerup', {});
  }
  /* SE resize: drag the SE corner (480,800) inwards by (70,90) */
  pdrag(470, 790, 400, 700);
  box = cropBox();
  check(box && Math.abs(box.w / box.h - 0.6) < 0.02 && approx(box.w, 410, 2),
    'portrait: SE resize keeps 3:5 (w/h ~ 0.6, w 480 -> ~410), got w=' +
    (box && box.w) + ' h=' + (box && box.h));

  /* --- upload posts to /upload?orient=v in portrait --- */
  getEl('btnUpload').fire('click', {});
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  /* v2.4: the landscape export test above already posted one /upload,
   * so find THIS one by its exact URL, not the first /upload call. */
  const upCall = fetchCalls.find((c) => String(c.url) === '/upload?orient=v');
  check(!!upCall && upCall.url === '/upload?orient=v',
    'upload POSTs to /upload?orient=v in portrait, got ' + (upCall && upCall.url));
  check(!!upCall && !!upCall.body && !!upCall.body.fields && !!upCall.body.fields.wallpaper,
    'upload sends the wallpaper field');

  /* --- server sync: the toast switched back to landscape --- */
  statusOrient = 'h';   /* as if the board's toast dropdown changed it */
  await context.pollOrient();
  check(cvEl.width === 800 && cvEl.height === 480,
    'server sync: /status orient=h switches the page back to 800x480, got ' +
    cvEl.width + 'x' + cvEl.height);
  check(getEl('cropNote').textContent.indexOf('5:3') >= 0,
    'server sync: crop note says 5:3 again');
  box = cropBox();
  check(box && box.x === 0 && box.y === 0 && box.w === 800 && box.h === 480,
    'server sync: crop resets to the full 800x480 frame');

  /* --- v2.4 (item 1b): the crop must survive the 3s /status polls --- */
  /* Root cause (verified in the page source): setOrient() reset the
   * crop to the full frame on EVERY call, and pollOrient() calls it
   * every 3s even when the orientation did not change -- so a few
   * seconds after adjusting the crop it reverted. The fix returns
   * early when the orientation is unchanged. */
  drag(780, 460, 610, 366);
  box = cropBox();
  check(box && approx(box.w, 630, 2) && box.x === 0 && box.y === 0,
    'persistence setup: crop shrunk to w~630, got w=' + (box && box.w));
  const kept = { x: box.x, y: box.y, w: box.w, h: box.h };
  /* three poll cycles with the server reporting the SAME orientation */
  await context.pollOrient();
  await context.pollOrient();
  await context.pollOrient();
  await new Promise((r) => setImmediate(r));
  box = cropBox();
  check(box && approx(box.x, kept.x, 1) && approx(box.y, kept.y, 1) &&
    approx(box.w, kept.w, 1) && approx(box.h, kept.h, 1),
    'crop survives three unchanged /status polls (no revert to full frame), got (' +
    (box && box.x) + ',' + (box && box.y) + ',' + (box && box.w) + ',' + (box && box.h) + ')');

  /* --- layout audit (static): the 390px-viewport overflow fixes --- */
  const style = (html.match(/<style>([\s\S]*?)<\/style>/) || ['', ''])[1];
  check(/<meta name="viewport"[^>]*width=device-width/.test(html),
    'viewport meta sets width=device-width');
  check(!/\.row span \{[^}]*white-space:\s*nowrap/.test(style),
    'no white-space:nowrap on .row span (the long crop note can wrap now)');
  check(/\.row span\.lbl \{[^}]*white-space:\s*nowrap/.test(style),
    'nowrap is scoped to short .lbl labels only');
  check(/input\[type=range\] \{[^}]*min-width:\s*0/.test(style),
    'range inputs have min-width:0 (flex rows can shrink)');
  check(/body \{[^}]*overflow-x:\s*hidden/.test(style),
    'body has overflow-x:hidden as a guard');
  const fixedWidths = [...style.matchAll(/width:\s*(\d+)px/g)].map((m) => +m[1]);
  check(fixedWidths.length === 0 || Math.max(...fixedWidths) <= 390,
    'no fixed px width wider than a 390px viewport (found: ' + fixedWidths.join(',') + ')');
  check(/#stage \{[^}]*width:\s*100%/.test(style), '#stage is width:100% (scales to the container)');
  check(/#current \{[^}]*width:\s*100%/.test(style), '#current image is width:100%');
  check(/\.shot img \{[^}]*width:\s*100%/.test(style), 'screenshot thumbnails are width:100%');

  /* --- v2.6 (item 1b): the orientation-row note must not be squeezed
   * into a 1-character-wide column on a ~390px viewport (IMG_4445) --- */
  check(/\.row \{[^}]*flex-wrap:\s*wrap/.test(style),
    '.row has flex-wrap:wrap (a row that cannot fit wraps instead of overflowing)');
  check(/\.row \.note \{[^}]*min-width:\s*0/.test(style),
    '.row .note has min-width:0 (note text can shrink and wrap)');
  const orientBtn = html.indexOf('id="btnOrientH"');
  const orientNote = html.indexOf('与板上 toast');
  check(orientBtn >= 0 && orientNote > html.indexOf('</div>', orientBtn),
    'the orientation note sits OUTSIDE the flex row (its own line, never squeezed)');
  check(/#stageBg \{[^}]*opacity:\s*\.35/.test(style),
    '#stageBg is dimmed (opacity .35) so the hint stays readable');
  check(/<img id="stageBg"[^>]*>/.test(html), 'stage has a #stageBg img element');
  check(/<input type="password" id="apiKey"/.test(html),
    'API Key input is type=password (key never shown on screen)');

  /* --- v2.6 (item 5): API Key save flow (stub fetch) --- */
  const apiKeyEl = getEl('apiKey');
  const btnApiKey = getEl('btnApiKey');
  const callsBefore = fetchCalls.length;
  apiKeyEl.value = '';
  btnApiKey.fire('click', {});
  await new Promise((r) => setImmediate(r));
  check(fetchCalls.length === callsBefore,
    'empty API Key does not POST (button refuses an empty key)');
  check(getEl('status').textContent.indexOf('Key 为空') >= 0,
    'empty API Key shows a "Key 为空" hint in the status line');
  apiKeyEl.value = 'sk-test-abc';
  btnApiKey.fire('click', {});
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  const keyCalls = fetchCalls.filter((c) => String(c.url).startsWith('/apikey'));
  check(keyCalls.length === 1 && keyCalls[0].method === 'POST' &&
    String(keyCalls[0].body).indexOf('api_key=sk-test-abc') >= 0,
    'saving posts api_key=... to POST /apikey, got ' + JSON.stringify(keyCalls));
  check(getEl('apiKeyState').textContent.indexOf('已保存') >= 0,
    'API Key state shows 已保存 after saving, got ' + getEl('apiKeyState').textContent);
  check(apiKeyEl.value === '', 'API Key input is cleared after saving');
  check(getEl('status').textContent.indexOf('已保存') >= 0,
    'status line confirms the save');
  check(getEl('status').textContent.indexOf('sk-test-abc') < 0,
    'the key value never appears in the status line');

  /* --- v2.11: weather Key section + save flow (stub fetch) --- */
  check(/<input type=\"password\" id=\"weatherKey\"[^>]*>/.test(html),
    'weather Key input is type=password (key never shown on screen)');
  check(/<button[^>]*id=\"btnWeatherKey\"[^>]*>/.test(html),
    'weather Key save button exists');
  const wxKeyEl = getEl('weatherKey');
  const btnWxKey = getEl('btnWeatherKey');
  const wxCallsBefore = fetchCalls.length;
  wxKeyEl.value = '';
  btnWxKey.fire('click', {});
  await new Promise((r) => setImmediate(r));
  check(fetchCalls.length === wxCallsBefore,
    'empty weather Key does not POST (button refuses an empty key)');
  check(getEl('status').textContent.indexOf('Key 为空') >= 0,
    'empty weather Key shows a "Key 为空" hint in the status line');
  wxKeyEl.value = 'qw-test-xyz';
  btnWxKey.fire('click', {});
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));
  const wxKeyCalls = fetchCalls.filter((c) => String(c.url).startsWith('/weatherkey'));
  check(wxKeyCalls.length === 1 && wxKeyCalls[0].method === 'POST' &&
    String(wxKeyCalls[0].body).indexOf('api_key=') === 0,
    'saving posts api_key=<redacted> to POST /weatherkey, got ' + JSON.stringify(wxKeyCalls));
  check(getEl('weatherKeyState').textContent.indexOf('已保存') >= 0,
    'weather Key state shows 已保存 after saving, got ' + getEl('weatherKeyState').textContent);
  check(wxKeyEl.value === '', 'weather Key input is cleared after saving');
  check(getEl('status').textContent.indexOf('已保存') >= 0,
    'status line confirms the weather Key save');
  check(getEl('status').textContent.indexOf('qw-test-xyz') < 0,
    'the weather key value never appears in the status line');
  check(getEl('status').textContent.indexOf('sk-test-abc') < 0,
    'the weather save did not leak the chat key into the status line');

  console.log(failures ? 'PAGE TEST: ' + failures + ' FAILURES' : 'PAGE TEST: all checks passed');
  process.exit(failures ? 1 : 0);
}

main().catch((e) => { console.log('FAIL: test threw: ' + (e && e.stack || e)); process.exit(1); });
