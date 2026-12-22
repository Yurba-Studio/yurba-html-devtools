// remote debugging client; Node 22+ for the built-in WebSocket

import { spawn } from 'node:child_process';
import { writeFile } from 'node:fs/promises';

const sleep = ms => new Promise(r => setTimeout(r, ms));

class Session {
  static open(url) {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(url);
      ws.onopen = () => resolve(new Session(ws));
      ws.onerror = e => reject(new Error('cannot connect to ' + url + (e && e.message ? ': ' + e.message : '')));
    });
  }

  constructor(ws) {
    this.ws = ws;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
    this.closed = false;
    ws.onmessage = e => this.receive(String(e.data));

    ws.onclose = () => {
      this.closed = true;

      for (const { reject } of this.pending.values())
        reject(new Error('the connection closed'));

      this.pending.clear();
    };
  }

  receive(text) {
    let msg;
    try {
      msg = JSON.parse(text);
    } catch {
      return;
    }

    if (msg.id && this.pending.has(msg.id)) {
      const { resolve, reject, method } = this.pending.get(msg.id);
      this.pending.delete(msg.id);

      if (msg.error) reject(new Error(method + ': ' + (typeof msg.error === 'string' ? msg.error : msg.error.message)));
      else resolve(msg.result || {});
      return;
    }

    if (msg.method) {
      for (const fn of this.listeners.get(msg.method) || [])
        fn(msg.params || {});
    }
  }

  send(method, params = {}) {
    if (this.closed) return Promise.reject(new Error(method + ': the connection is closed'));

    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject, method });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, new Set());
    this.listeners.get(method).add(fn);
    return () => this.listeners.get(method).delete(fn);
  }

  waitFor(method, predicate = () => true, timeout = 30000) {
    return new Promise((resolve, reject) => {
      const off = this.on(method, p => {
        if (!predicate(p)) return;

        off();
        clearTimeout(timer);
        resolve(p);
      });

      const timer = setTimeout(() => {
        off();
        reject(new Error('timeout waiting for ' + method));
      }, timeout);
    });
  }

  close() {
    try {
      this.ws.close();
    } catch { }
  }
}

// KeyboardEvent.key -> [Windows virtual key, typed text]
const KEYS = {
  Enter: [13, '\r'], Tab: [9, '\t'], Backspace: [8], Escape: [27], Delete: [46], Insert: [45], Home: [36], End: [35],
  PageUp: [33], PageDown: [34], ArrowLeft: [37], ArrowUp: [38], ArrowRight: [39], ArrowDown: [40], ' ': [32, ' '],
  Space: [32, ' '], Shift: [16], Control: [17], Alt: [18], Meta: [91],
};

const MODIFIERS = { Alt: 1, Control: 2, Meta: 4, Shift: 8 };

function keyInfo(key) {
  if (KEYS[key]) return { key: key === 'Space' ? ' ' : key, vk: KEYS[key][0], text: KEYS[key][1] };

  if (/^F\d{1,2}$/.test(key)) return { key, vk: 111 + +key.slice(1) };

  if (key.length === 1) {
    const up = key.toUpperCase();
    const vk = /[A-Z0-9]/.test(up) ? up.charCodeAt(0) : 0;

    return { key, vk, text: key };
  }

  return { key, vk: 0 };
}

export class Page {
  constructor(browser, target) {
    this.browser = browser;
    this.target = target;
    this.session = null;
    this.timeout = 30000;
  }

  get id() { return this.target.id; }

  async _s() {
    // calls at the same time share one connection: a second one to the same page takes it over, and what was
    // asked on the first goes unanswered
    // (session set to null asks for a new connection, as after the page's process died)
    if (!this._opening || (this._opened && !this.session)) {
      this._opened = false;
      const opening = Session.open(this.target.webSocketDebuggerUrl).then(s => {
        this._opened = true;
        return (this.session = s);
      }, e => {
        if (this._opening === opening) this._opening = null;
        throw e;
      });

      this._opening = opening;
    }

    return this._opening;
  }

  async send(method, params) {
    return (await this._s()).send(method, params);
  }

  async onConsole(fn) {
    (await this._s()).on('Console.message', p => fn({ level: p.level, text: p.text }));
  }

  // a jump within the same document loads nothing, so then the address is awaited
  async goto(url, { timeout = this.timeout } = {}) {
    const s = await this._s();
    const here = await this.url().catch(() => '');
    const strip = u => u.replace(/#.*$/, '');

    if (here && url.includes('#') && strip(here) === strip(url)) {
      await s.send('Page.navigate', { url });
      await this.waitForFunction('location.href === ' + JSON.stringify(url), { timeout }).catch(() => { });
      return this;
    }

    // Wait for the new document's load only. The previous one (about:blank right after launch) may still be
    // finishing; its Page.loaded comes before the Page.navigate reply or carries the old URL.
    let asked = false;
    const stale = p => !asked || (here && p.url === here && strip(here) !== strip(url));
    const loaded = s.waitFor('Page.loaded', p => !stale(p), timeout);

    await s.send('Page.navigate', { url });
    asked = true;
    await loaded;
    return this;
  }

  // The program's Back and Forward buttons. They may load a document or only move inside the page shown, so
  // nothing is waited for here.
  async goBack() {
    await (await this._s()).send('Page.goBack');
  }

  async goForward() {
    await (await this._s()).send('Page.goForward');
  }

  async reload({ timeout = this.timeout } = {}) {
    const s = await this._s();
    const loaded = s.waitFor('Page.loaded', () => true, timeout);

    await s.send('Page.reload');
    await loaded;
  }

  async waitForLoad({ timeout = this.timeout } = {}) {
    await this.waitForFunction(() => document.readyState === 'complete', { timeout });
  }

  // fn with JSON arguments, or an expression; promises are awaited, script errors thrown
  async evaluate(fn, ...args) {
    const expr = typeof fn === 'function' ? '(' + fn + ')(...' + JSON.stringify(args) + ')' : String(fn);

    const s = await this._s();

    // Runtime.asyncResult may arrive before the reply naming its evalId
    const code = 'JSON.stringify(await (' + expr + '))';

    if (!s.asyncResults) {
      s.asyncResults = new Map();

      s.on('Runtime.asyncResult', p => {
        const waiter = s.asyncWaiters && s.asyncWaiters.get(p.evalId);
        if (waiter) {
          s.asyncWaiters.delete(p.evalId);
          waiter(p);
        } else {
          s.asyncResults.set(p.evalId, p);
        }
      });

      s.asyncWaiters = new Map();
    }

    const r = await s.send('Runtime.evaluate', { expression: code, silent: true });

    let result;
    if (r.pending) {
      const p = s.asyncResults.get(r.pending) || await new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
          s.asyncWaiters.delete(r.pending);
          reject(new Error('evaluate timed out'));
        }, this.timeout);

        s.asyncWaiters.set(r.pending, q => {
          clearTimeout(timer);
          resolve(q);
        });
      });

      s.asyncResults.delete(r.pending);
      if (p.exception) throw new Error(p.text || 'script error');
      result = p.result;
    } else if (r.exception) {
      throw new Error(r.text || 'script error');
    } else {
      result = r.result;
    }

    if (!result || result.type === 'undefined' || result.value === undefined) return undefined;
    return JSON.parse(result.value);
  }

  async title() {
    return this.evaluate(() => document.title);
  }

  async url() {
    return this.evaluate(() => location.href);
  }

  async content() {
    return this.evaluate(() => document.documentElement.outerHTML);
  }

  async textContent(selector) {
    return this.evaluate(s => {
      const e = document.querySelector(s);
      return e ? e.textContent : null;
    }, selector);
  }

  async inputValue(selector) {
    return this.evaluate(s => {
      const e = document.querySelector(s);
      return e ? e.value : null;
    }, selector);
  }

  async $(selector) {
    return (await this.send('DOM.querySelector', { nodeId: 0, selector })).nodeId || 0;
  }

  async $$(selector) {
    return (await this.send('DOM.querySelectorAll', { nodeId: 0, selector })).nodeIds || [];
  }

  // visible: the element has a box
  async waitForSelector(selector, { timeout = this.timeout, visible = true } = {}) {
    const end = Date.now() + timeout;

    for (; ;) {
      const id = await this.$(selector);
      if (id) {
        if (!visible) return id;
        try {
          await this.send('DOM.getBoxModel', { nodeId: id });
          return id;
        } catch { }
      }

      if (Date.now() > end) throw new Error('timeout waiting for ' + selector);
      await sleep(100);
    }
  }

  async waitForFunction(fn, { timeout = this.timeout, polling = 100 } = {}) {
    const end = Date.now() + timeout;

    for (; ;) {
      let ok = false;
      try {
        ok = await this.evaluate(fn);
      } catch { }

      if (ok) return ok;
      if (Date.now() > end) throw new Error('timeout waiting for a function');
      await sleep(polling);
    }
  }

  waitForTimeout(ms) {
    return sleep(ms);
  }

  // viewport CSS px
  async _point(selector, timeout) {
    const id = await this.waitForSelector(selector, { timeout });
    await this.send('DOM.scrollIntoView', { nodeId: id });

    const { model } = await this.send('DOM.getBoxModel', { nodeId: id });
    const q = model.border;

    return { x: (q[0] + q[2]) / 2, y: (q[1] + q[5]) / 2 };
  }

  // resolves to the CSS cursor the view shows afterwards ('pointer', 'default'...), where the program reports it
  async mouse(type, x, y, opts = {}) {
    const result = await this.send('Input.dispatchMouseEvent', {
      type,
      x,
      y,
      button: opts.button || 'left',
      clickCount: opts.clickCount || 1,
      deltaX: opts.deltaX || 0,
      deltaY: opts.deltaY || 0,
      modifiers: opts.modifiers || 0,
    });

    return result && result.cursor;
  }

  async clickAt(x, y, { button = 'left', clickCount = 1 } = {}) {
    await this.mouse('mouseMoved', x, y);

    for (let i = 1; i <= clickCount; i++) {
      await this.mouse('mousePressed', x, y, { button, clickCount: i });
      await this.mouse('mouseReleased', x, y, { button, clickCount: i });
    }
  }

  async click(selector, { button = 'left', clickCount = 1, timeout = this.timeout } = {}) {
    const p = await this._point(selector, timeout);
    await this.clickAt(p.x, p.y, { button, clickCount });
  }

  async dblclick(selector, opts = {}) {
    return this.click(selector, { ...opts, clickCount: 2 });
  }

  async hover(selector, { timeout = this.timeout } = {}) {
    const p = await this._point(selector, timeout);
    await this.mouse('mouseMoved', p.x, p.y);
  }

  // CSS px, positive scrolls down
  async wheel(deltaY, { x, y, deltaX = 0 } = {}) {
    if (x === undefined) {
      const m = await this.send('Page.getLayoutMetrics');
      x = m.cssVisualViewport.clientWidth / 2;
      y = m.cssVisualViewport.clientHeight / 2;
    }

    await this.mouse('mouseWheel', x, y, { deltaX, deltaY });
  }

  // 'Enter', 'a', 'Control+A'
  async press(chord) {
    const parts = chord.split('+');
    const main = keyInfo(parts.pop());

    let modifiers = 0;

    for (const m of parts) {
      modifiers |= MODIFIERS[m] || 0;
      const k = keyInfo(m);

      await this.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k.key, windowsVirtualKeyCode: k.vk, modifiers });
    }

    // a chord with Control or Alt types nothing
    const text = modifiers & 3 ? '' : main.text || '';
    await this.send('Input.dispatchKeyEvent', {
      type: text ? 'keyDown' : 'rawKeyDown',
      key: main.key,
      text,
      windowsVirtualKeyCode: main.vk,
      modifiers,
    });
    await this.send('Input.dispatchKeyEvent', { type: 'keyUp', key: main.key, windowsVirtualKeyCode: main.vk, modifiers });

    for (const m of parts.reverse()) {
      const k = keyInfo(m);
      modifiers &= ~(MODIFIERS[m] || 0);

      await this.send('Input.dispatchKeyEvent', { type: 'keyUp', key: k.key, windowsVirtualKeyCode: k.vk, modifiers });
    }
  }

  async type(selectorOrText, maybeText, { delay = 0 } = {}) {
    let text = selectorOrText;

    if (maybeText !== undefined) {
      await this.click(selectorOrText);
      text = maybeText;
    }

    for (const ch of String(text)) {
      await this.press(ch === '\n' ? 'Enter' : ch);
      if (delay) await sleep(delay);
    }
  }

  async fill(selector, text) {
    await this.click(selector);
    await this.press('Control+A');

    if (text === '') await this.press('Backspace');
    else await this.send('Input.insertText', { text: String(text) });
  }

  // clip in page CSS px
  async screenshot({ path, clip } = {}) {
    const r = await this.send('Page.captureScreenshot', clip ? { format: 'png', clip } : { format: 'png' });
    const png = Buffer.from(r.data, 'base64');

    if (path) await writeFile(path, png);
    return png;
  }

  async close() {
    if (this.session) this.session.close();

    await this.browser._browserSession().then(s => s.send('Target.closeTarget', { targetId: this.id })).catch(() => { });
  }
}

export class Browser {
  constructor(endpoint, proc) {
    this.endpoint = endpoint.replace(/\/$/, '');
    this.proc = proc || null;
    this._bs = null;
    this._pages = new Map();
  }

  async _json(path) {
    const r = await fetch(this.endpoint + path);
    if (!r.ok) throw new Error(path + ': HTTP ' + r.status);

    return r.json();
  }

  async _browserSession() {
    if (!this._bsOpening) {
      this._bsOpening = this._json('/json/version')
        .then(v => Session.open(v.webSocketDebuggerUrl))
        .then(s => (this._bs = s), e => {
          this._bsOpening = null;
          throw e;
        });
    }

    return this._bsOpening;
  }

  async version() {
    return this._json('/json/version');
  }

  async pages() {
    const list = (await this._json('/json/list')).filter(t => t.type === 'page');

    return list.map(t => {
      if (!this._pages.has(t.id)) this._pages.set(t.id, new Page(this, t));

      const p = this._pages.get(t.id);
      p.target = t;
      return p;
    });
  }

  async page({ timeout = 15000 } = {}) {
    const end = Date.now() + timeout;

    for (; ;) {
      const pages = await this.pages().catch(() => []);
      if (pages.length) return pages[0];

      if (Date.now() > end) throw new Error('no page appeared');
      await sleep(100);
    }
  }

  // brings the page's tab to the front
  async activate(page) {
    const s = await this._browserSession();
    await s.send('Target.activateTarget', { targetId: typeof page === 'string' ? page : page.id });
  }

  async newPage(url = 'about:blank', { timeout = 30000 } = {}) {
    const s = await this._browserSession();
    const { targetId } = await s.send('Target.createTarget', { url });

    const end = Date.now() + timeout;

    for (; ;) {
      const page = (await this.pages()).find(p => p.id === targetId);
      if (page) {
        if (url !== 'about:blank') await page.waitForLoad({ timeout: Math.max(1000, end - Date.now()) });
        return page;
      }

      if (Date.now() > end) throw new Error('the new page did not appear');
      await sleep(100);
    }
  }

  // ends the program only if launch() started it
  async close() {
    for (const p of this._pages.values())
      if (p.session) p.session.close();

    if (this.proc) {
      const running = this.proc.exitCode === null && this.proc.signalCode === null;
      const exited = running ? new Promise(r => this.proc.once('exit', r)) : Promise.resolve();

      try {
        await (await this._browserSession()).send('Browser.close');
      } catch { }

      if (this._bs) this._bs.close();

      const t = setTimeout(() => {
        try {
          this.proc.kill();
        } catch { }
      }, 5000);

      await exited;
      clearTimeout(t);
    } else if (this._bs) {
      this._bs.close();
    }
  }
}

export async function connect(endpoint) {
  const b = new Browser(endpoint);
  await b.version();
  return b;
}

// env YURBA_BROWSER_PROFILE gives tests a profile folder of their own
export async function launch({ executablePath, args = [], env = {}, timeout = 15000, port = 0 } = {}) {
  if (!executablePath) throw new Error('launch: executablePath is required');

  const proc = spawn(executablePath, ['--remote-debugging-port=' + port, ...args], {
    stdio: ['ignore', 'ignore', 'pipe'],
    env: { ...process.env, ...env },
  });

  const endpoint = await new Promise((resolve, reject) => {
    let text = '';

    const timer = setTimeout(() => {
      try {
        proc.kill();
      } catch { }

      reject(new Error('the program did not start its remote debugging in time'));
    }, timeout);

    proc.stderr.on('data', d => {
      text += d;

      const m = /DevTools listening on ws:\/\/127\.0\.0\.1:(\d+)\//.exec(text);
      if (m) {
        clearTimeout(timer);
        resolve('http://127.0.0.1:' + m[1]);
      }
    });

    proc.once('exit', code => {
      clearTimeout(timer);
      reject(new Error('the program exited (' + code + ') before remote debugging started'));
    });

    proc.once('error', e => {
      clearTimeout(timer);
      reject(e);
    });
  });

  return new Browser(endpoint, proc);
}
