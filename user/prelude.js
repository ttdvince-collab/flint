(function () {
  const F = __flint;
  const P = Node.prototype;
  const win = globalThis;
  const doc = F.document;
  const def = (obj, name, get, set) =>
    Object.defineProperty(obj, name, { get, set, configurable: true, enumerable: false });
  const value = (obj, name, fn) =>
    Object.defineProperty(obj, name, { value: fn, writable: true, configurable: true, enumerable: false });

  win.window = win;
  win.self = win;
  win.top = win;
  win.parent = win;
  win.frames = win;
  win.document = doc;

  const constructors = ["Element", "HTMLElement", "Text", "Comment", "Document", "DocumentFragment", "EventTarget",
    "HTMLDivElement", "HTMLSpanElement", "HTMLAnchorElement", "HTMLButtonElement", "HTMLInputElement",
    "HTMLFormElement", "HTMLImageElement", "HTMLCanvasElement", "HTMLSelectElement", "HTMLTextAreaElement",
    "HTMLScriptElement", "HTMLIFrameElement", "HTMLTemplateElement", "HTMLVideoElement", "HTMLMediaElement",
    "HTMLLIElement", "HTMLUListElement", "HTMLParagraphElement", "HTMLHeadingElement", "HTMLTableElement",
    "HTMLBodyElement", "HTMLHtmlElement", "HTMLHeadElement", "HTMLStyleElement", "HTMLLinkElement",
    "HTMLMetaElement", "HTMLOptionElement", "HTMLLabelElement", "SVGElement", "CharacterData", "HTMLDocument"];
  for (const name of constructors) {
    const fn = function () { throw new TypeError("Illegal constructor"); };
    fn.prototype = P;
    win[name] = fn;
  }
  Node.ELEMENT_NODE = 1; Node.TEXT_NODE = 3; Node.COMMENT_NODE = 8; Node.DOCUMENT_NODE = 9;
  Node.DOCUMENT_FRAGMENT_NODE = 11;

  const kids = (n) => { const out = []; for (let c = n.firstChild; c; c = c.nextSibling) out.push(c); return out; };
  const elems = (n) => kids(n).filter((c) => c.nodeType === 1);
  const walk = (root, fn) => {
    for (let c = root.firstChild; c; c = c.nextSibling) {
      if (c.nodeType === 1) {
        if (fn(c) === false) return false;
        if (walk(c, fn) === false) return false;
      }
    }
  };
  const toNode = (x) => (x instanceof Node ? x : F.create(3, String(x)));

  def(P, "children", function () { return elems(this); });
  def(P, "childElementCount", function () { return elems(this).length; });
  def(P, "firstElementChild", function () { return elems(this)[0] || null; });
  def(P, "lastElementChild", function () { const e = elems(this); return e[e.length - 1] || null; });
  def(P, "nextElementSibling", function () {
    let n = this.nextSibling; while (n && n.nodeType !== 1) n = n.nextSibling; return n;
  });
  def(P, "previousElementSibling", function () {
    let n = this.previousSibling; while (n && n.nodeType !== 1) n = n.previousSibling; return n;
  });
  def(P, "parentElement", function () { const p = this.parentNode; return p && p.nodeType === 1 ? p : null; });
  value(P, "hasChildNodes", function () { return !!this.firstChild; });

  const reflect = (name, attr) => def(P, name, function () { return this.getAttribute(attr) || ""; },
    function (v) { this.setAttribute(attr, String(v)); });
  reflect("id", "id");
  reflect("className", "class");
  reflect("title", "title");
  reflect("name", "name");
  reflect("alt", "alt");
  reflect("placeholder", "placeholder");
  reflect("rel", "rel");
  reflect("target", "target");
  reflect("htmlFor", "for");
  reflect("lang", "lang");
  reflect("role", "role");
  def(P, "type", function () {
    const t = this.getAttribute("type");
    if (t) return t.toLowerCase();
    return this.tagName === "INPUT" ? "text" : this.tagName === "BUTTON" ? "submit" : "";
  }, function (v) { this.setAttribute("type", String(v)); });
  const flag = (name) => def(P, name, function () { return this.hasAttribute(name); },
    function (v) { if (v) this.setAttribute(name, ""); else this.removeAttribute(name); });
  ["hidden", "disabled", "required", "readOnly", "multiple", "selected", "autofocus", "defer", "async"]
    .forEach((n) => flag(n.toLowerCase() === n ? n : n.toLowerCase()));
  def(P, "readOnly", function () { return this.hasAttribute("readonly"); },
    function (v) { if (v) this.setAttribute("readonly", ""); else this.removeAttribute("readonly"); });
  const urlAttr = (name) => def(P, name, function () {
    const v = this.getAttribute(name); return v == null ? "" : F.resolve(v);
  }, function (v) { this.setAttribute(name, String(v)); });
  urlAttr("href");
  urlAttr("src");
  urlAttr("action");
  def(P, "innerText", function () { return this.textContent; }, function (v) { this.textContent = v; });
  def(P, "outerText", function () { return this.textContent; });
  def(P, "tabIndex", function () { return Number(this.getAttribute("tabindex") || -1); },
    function (v) { this.setAttribute("tabindex", String(v)); });

  class TokenList {
    constructor(el) { this.el = el; }
    get list() { return (this.el.getAttribute("class") || "").split(/\s+/).filter(Boolean); }
    set list(v) { this.el.setAttribute("class", v.join(" ")); }
    get length() { return this.list.length; }
    get value() { return this.list.join(" "); }
    item(i) { return this.list[i] ?? null; }
    contains(c) { return this.list.includes(c); }
    add(...cs) { const l = this.list; for (const c of cs) if (!l.includes(c)) l.push(c); this.list = l; }
    remove(...cs) { this.list = this.list.filter((c) => !cs.includes(c)); }
    toggle(c, force) {
      const has = this.contains(c);
      const want = force === undefined ? !has : !!force;
      if (want && !has) this.add(c);
      if (!want && has) this.remove(c);
      return want;
    }
    replace(a, b) { if (!this.contains(a)) return false; this.list = this.list.map((c) => (c === a ? b : c)); return true; }
    forEach(fn) { this.list.forEach(fn); }
    [Symbol.iterator]() { return this.list[Symbol.iterator](); }
    toString() { return this.value; }
  }
  def(P, "classList", function () { return new TokenList(this); });

  const kebab = (s) => s.replace(/[A-Z]/g, (m) => "-" + m.toLowerCase());
  const camel = (s) => s.replace(/-([a-z])/g, (_, c) => c.toUpperCase());
  const parseStyle = (text) => {
    const map = new Map();
    for (const part of (text || "").split(";")) {
      const i = part.indexOf(":");
      if (i > 0) map.set(part.slice(0, i).trim().toLowerCase(), part.slice(i + 1).trim());
    }
    return map;
  };
  const writeStyle = (el, map) => {
    const text = [...map].map(([k, v]) => k + ": " + v).join("; ");
    if (text) el.setAttribute("style", text); else el.removeAttribute("style");
  };
  const styleFor = (el) => new Proxy({}, {
    get(_, prop) {
      if (typeof prop !== "string") return undefined;
      const map = parseStyle(el.getAttribute("style"));
      if (prop === "cssText") return el.getAttribute("style") || "";
      if (prop === "setProperty") return (k, v) => { map.set(k, String(v)); writeStyle(el, map); };
      if (prop === "getPropertyValue") return (k) => map.get(k) || "";
      if (prop === "removeProperty") return (k) => { const old = map.get(k) || ""; map.delete(k); writeStyle(el, map); return old; };
      if (prop === "length") return map.size;
      return map.get(kebab(prop)) || "";
    },
    set(_, prop, v) {
      if (prop === "cssText") { el.setAttribute("style", String(v)); return true; }
      const map = parseStyle(el.getAttribute("style"));
      const key = kebab(String(prop));
      if (v === null || v === "" || v === undefined) map.delete(key); else map.set(key, String(v));
      writeStyle(el, map);
      return true;
    },
  });
  def(P, "style", function () { return styleFor(this); }, function (v) { this.setAttribute("style", String(v)); });
  def(P, "dataset", function () {
    const el = this;
    return new Proxy({}, {
      get(_, prop) { if (typeof prop !== "string") return undefined; const v = el.getAttribute("data-" + kebab(prop)); return v == null ? undefined : v; },
      set(_, prop, v) { el.setAttribute("data-" + kebab(String(prop)), String(v)); return true; },
      deleteProperty(_, prop) { el.removeAttribute("data-" + kebab(String(prop))); return true; },
      has(_, prop) { return el.hasAttribute("data-" + kebab(String(prop))); },
      ownKeys() { return el.getAttributeNames().filter((n) => n.startsWith("data-")).map((n) => camel(n.slice(5))); },
      getOwnPropertyDescriptor(_, prop) {
        const v = el.getAttribute("data-" + kebab(String(prop)));
        return v == null ? undefined : { value: v, enumerable: true, configurable: true, writable: true };
      },
    });
  });
  def(P, "attributes", function () {
    return this.getAttributeNames().map((name) => ({ name, value: this.getAttribute(name) }));
  });

  const parseSelector = (text) => {
    const groups = [];
    let i = 0;
    const s = text.trim();
    let compound = null;
    let parts = [];
    let combinator = " ";
    const newCompound = () => ({ tag: null, id: null, classes: [], attrs: [], pseudos: [] });
    const flush = () => { if (compound) { parts.push({ combinator, compound }); compound = null; } };
    const ident = () => { const m = /^(?:\\.|[\w\u00a0-\uffff-])+/.exec(s.slice(i)); if (!m) throw new SyntaxError("bad selector " + text); i += m[0].length; return m[0].replace(/\\(.)/g, "$1"); };
    while (i < s.length) {
      const c = s[i];
      if (c === ",") { flush(); groups.push(parts); parts = []; combinator = " "; i++; while (s[i] === " ") i++; continue; }
      if (c === " " || c === ">" || c === "+" || c === "~") {
        let comb = " ";
        while (i < s.length && /[\s>+~]/.test(s[i])) { if (s[i] !== " " && s[i] !== "\n" && s[i] !== "\t") comb = s[i]; i++; }
        if (s[i] === "," || i >= s.length) continue;
        flush(); combinator = comb; continue;
      }
      if (!compound) compound = newCompound();
      if (c === "*") { i++; continue; }
      if (c === "#") { i++; compound.id = ident(); continue; }
      if (c === ".") { i++; compound.classes.push(ident()); continue; }
      if (c === "[") {
        const end = s.indexOf("]", i);
        const body = s.slice(i + 1, end);
        i = end + 1;
        const m = /^\s*([\w:-]+)\s*(?:([~|^$*]?=)\s*(?:"([^"]*)"|'([^']*)'|([^\s\]]*)))?\s*(i)?\s*$/.exec(body);
        if (m) compound.attrs.push({ name: m[1].toLowerCase(), op: m[2], value: m[3] ?? m[4] ?? m[5] ?? "", fold: !!m[6] });
        continue;
      }
      if (c === ":") {
        i++;
        if (s[i] === ":") i++;
        const name = ident().toLowerCase();
        let arg = null;
        if (s[i] === "(") {
          let depth = 1; const start = ++i;
          while (i < s.length && depth) { if (s[i] === "(") depth++; else if (s[i] === ")") depth--; i++; }
          arg = s.slice(start, i - 1);
        }
        compound.pseudos.push({ name, arg });
        continue;
      }
      compound.tag = ident().toLowerCase();
    }
    flush();
    groups.push(parts);
    return groups;
  };
  const nth = (arg, index) => {
    arg = arg.replace(/\s/g, "").toLowerCase();
    if (arg === "odd") return index % 2 === 1;
    if (arg === "even") return index % 2 === 0;
    const m = /^([+-]?\d*)n([+-]\d+)?$/.exec(arg);
    if (!m) return index === Number(arg);
    const a = m[1] === "" || m[1] === "+" ? 1 : m[1] === "-" ? -1 : Number(m[1]);
    const b = Number(m[2] || 0);
    return a === 0 ? index === b : (index - b) / a >= 0 && (index - b) % a === 0;
  };
  const matchCompound = (el, c) => {
    if (el.nodeType !== 1) return false;
    if (c.tag && el.localName !== c.tag) return false;
    if (c.id && el.getAttribute("id") !== c.id) return false;
    if (c.classes.length) {
      const list = (el.getAttribute("class") || "").split(/\s+/);
      for (const k of c.classes) if (!list.includes(k)) return false;
    }
    for (const a of c.attrs) {
      let v = el.getAttribute(a.name);
      if (v == null) return false;
      if (!a.op) continue;
      let want = a.value;
      if (a.fold) { v = v.toLowerCase(); want = want.toLowerCase(); }
      if (a.op === "=" && v !== want) return false;
      if (a.op === "~=" && !v.split(/\s+/).includes(want)) return false;
      if (a.op === "^=" && !v.startsWith(want)) return false;
      if (a.op === "$=" && !v.endsWith(want)) return false;
      if (a.op === "*=" && !v.includes(want)) return false;
      if (a.op === "|=" && v !== want && !v.startsWith(want + "-")) return false;
    }
    for (const p of c.pseudos) {
      const siblings = el.parentNode ? elems(el.parentNode) : [el];
      const index = siblings.indexOf(el) + 1;
      if (p.name === "first-child" && index !== 1) return false;
      if (p.name === "last-child" && index !== siblings.length) return false;
      if (p.name === "only-child" && siblings.length !== 1) return false;
      if (p.name === "nth-child" && !nth(p.arg, index)) return false;
      if (p.name === "nth-last-child" && !nth(p.arg, siblings.length - index + 1)) return false;
      if (p.name === "first-of-type" && siblings.filter((s) => s.localName === el.localName)[0] !== el) return false;
      if (p.name === "last-of-type") { const t = siblings.filter((s) => s.localName === el.localName); if (t[t.length - 1] !== el) return false; }
      if (p.name === "not" && matchesSelector(el, p.arg)) return false;
      if (p.name === "is" || p.name === "where") { if (!matchesSelector(el, p.arg)) return false; }
      if (p.name === "has" && !el.querySelector(p.arg)) return false;
      if (p.name === "checked" && !el.checked) return false;
      if (p.name === "disabled" && !el.hasAttribute("disabled")) return false;
      if (p.name === "enabled" && el.hasAttribute("disabled")) return false;
      if (p.name === "empty" && el.firstChild) return false;
      if (p.name === "root" && el !== doc.documentElement) return false;
      if (["hover", "focus", "active", "visited", "focus-within", "focus-visible", "target"].includes(p.name)) return false;
    }
    return true;
  };
  const matchParts = (el, parts, index) => {
    const { combinator, compound } = parts[index];
    if (!matchCompound(el, compound)) return false;
    if (index === 0) return true;
    const prev = parts[index - 1];
    void prev;
    if (combinator === " ") {
      for (let a = el.parentNode; a && a.nodeType === 1; a = a.parentNode) if (matchParts(a, parts, index - 1)) return true;
      return false;
    }
    if (combinator === ">") { const a = el.parentNode; return !!a && a.nodeType === 1 && matchParts(a, parts, index - 1); }
    if (combinator === "+") { const s = el.previousElementSibling; return !!s && matchParts(s, parts, index - 1); }
    if (combinator === "~") {
      for (let s = el.previousElementSibling; s; s = s.previousElementSibling) if (matchParts(s, parts, index - 1)) return true;
      return false;
    }
    return false;
  };
  const cache = new Map();
  const compile = (sel) => { let g = cache.get(sel); if (!g) { g = parseSelector(sel); if (cache.size > 200) cache.clear(); cache.set(sel, g); } return g; };
  const matchesSelector = (el, sel) => compile(String(sel)).some((parts) => parts.length && matchParts(el, parts, parts.length - 1));
  value(P, "matches", function (sel) { return matchesSelector(this, sel); });
  value(P, "webkitMatchesSelector", P.matches);
  value(P, "closest", function (sel) {
    for (let e = this; e && e.nodeType === 1; e = e.parentNode) if (matchesSelector(e, sel)) return e;
    return null;
  });
  value(P, "querySelectorAll", function (sel) {
    const out = [];
    const groups = compile(String(sel));
    walk(this, (e) => { if (groups.some((parts) => parts.length && matchParts(e, parts, parts.length - 1))) out.push(e); });
    out.item = (i) => out[i] || null;
    return out;
  });
  value(P, "querySelector", function (sel) {
    let found = null;
    const groups = compile(String(sel));
    walk(this, (e) => { if (groups.some((parts) => parts.length && matchParts(e, parts, parts.length - 1))) { found = e; return false; } });
    return found;
  });
  value(P, "getElementsByTagName", function (tag) {
    tag = String(tag).toLowerCase();
    const out = [];
    walk(this, (e) => { if (tag === "*" || e.localName === tag) out.push(e); });
    out.item = (i) => out[i] || null;
    return out;
  });
  value(P, "getElementsByClassName", function (names) {
    const want = String(names).split(/\s+/).filter(Boolean);
    const out = [];
    walk(this, (e) => { const l = (e.getAttribute("class") || "").split(/\s+/); if (want.every((w) => l.includes(w))) out.push(e); });
    out.item = (i) => out[i] || null;
    return out;
  });
  value(P, "append", function (...nodes) { for (const n of nodes) this.appendChild(toNode(n)); });
  value(P, "prepend", function (...nodes) { const first = this.firstChild; for (const n of nodes) this.insertBefore(toNode(n), first); });
  value(P, "remove", function () { if (this.parentNode) this.parentNode.removeChild(this); });
  value(P, "before", function (...nodes) { const p = this.parentNode; if (p) for (const n of nodes) p.insertBefore(toNode(n), this); });
  value(P, "after", function (...nodes) {
    const p = this.parentNode; if (!p) return;
    const next = this.nextSibling;
    for (const n of nodes) p.insertBefore(toNode(n), next);
  });
  value(P, "replaceWith", function (...nodes) { this.before(...nodes); this.remove(); });
  value(P, "replaceChildren", function (...nodes) { while (this.firstChild) this.removeChild(this.firstChild); this.append(...nodes); });
  value(P, "insertAdjacentHTML", function (where, html) {
    const tmp = F.create(1, "div");
    tmp.innerHTML = html;
    const frag = F.create(11, "");
    while (tmp.firstChild) frag.appendChild(tmp.firstChild);
    this.insertAdjacentElement(where, frag);
  });
  value(P, "insertAdjacentElement", function (where, node) {
    where = String(where).toLowerCase();
    if (where === "beforebegin") this.parentNode && this.parentNode.insertBefore(node, this);
    else if (where === "afterbegin") this.insertBefore(node, this.firstChild);
    else if (where === "beforeend") this.appendChild(node);
    else if (where === "afterend") this.parentNode && this.parentNode.insertBefore(node, this.nextSibling);
    return node;
  });
  value(P, "insertAdjacentText", function (where, text) { this.insertAdjacentElement(where, F.create(3, String(text))); });
  value(P, "toggleAttribute", function (name, force) {
    const want = force === undefined ? !this.hasAttribute(name) : !!force;
    if (want) this.setAttribute(name, ""); else this.removeAttribute(name);
    return want;
  });
  value(P, "getBoundingClientRect", function () { return { x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0 }; });
  value(P, "getClientRects", function () { return []; });
  for (const k of ["offsetWidth", "offsetHeight", "offsetTop", "offsetLeft", "clientWidth", "clientHeight", "scrollWidth", "scrollHeight", "scrollTop", "scrollLeft"])
    def(P, k, function () { return 0; }, function () {});
  def(P, "offsetParent", function () { return this.parentElement; });
  for (const k of ["scrollIntoView", "scrollTo", "scrollBy", "focus", "blur", "select", "setSelectionRange", "play", "pause", "load", "showModal", "close", "requestFullscreen"])
    value(P, k, function () {});
  value(P, "click", function () { dispatch(this, "click"); });
  value(P, "submit", function () { F.submit(this); });
  value(P, "requestSubmit", function () { if (dispatch(this, "submit")) F.submit(this); });
  value(P, "reset", function () {});
  value(P, "attachShadow", function () { return this; });
  value(P, "isEqualNode", function (o) { return !!o && this.outerHTML === o.outerHTML; });
  value(P, "isSameNode", function (o) { return this === o; });
  value(P, "compareDocumentPosition", function (o) { return this.contains(o) ? 20 : o.contains(this) ? 10 : 4; });
  value(P, "getRootNode", function () { let n = this; while (n.parentNode) n = n.parentNode; return n; });
  value(P, "normalize", function () {});
  def(P, "options", function () { return this.querySelectorAll("option"); });
  def(P, "selectedIndex", function () {
    const o = this.querySelectorAll("option");
    return o.findIndex((x) => x.value === this.value);
  }, function (i) { const o = this.querySelectorAll("option"); if (o[i]) this.value = o[i].value; });
  def(P, "elements", function () { return this.querySelectorAll("input, select, textarea, button"); });
  def(P, "form", function () { return this.closest("form"); });
  def(P, "content", function () { const f = F.create(11, ""); for (const c of kids(this)) f.appendChild(c.cloneNode(true)); return f; });

  const listeners = new WeakMap();
  const windowListeners = {};
  const listenersOf = (target) => {
    if (target === win) return windowListeners;
    let l = listeners.get(target);
    if (!l) { l = {}; listeners.set(target, l); }
    return l;
  };
  const addListener = function (type, fn, options) {
    if (!fn) return;
    const l = listenersOf(this);
    (l[type] = l[type] || []).push({ fn, once: !!(options && options.once), capture: options === true || !!(options && options.capture) });
    if (this !== win) F.listen(this, String(type));
  };
  const removeListener = function (type, fn) {
    const l = listenersOf(this);
    if (l[type]) l[type] = l[type].filter((x) => x.fn !== fn);
  };
  value(P, "addEventListener", addListener);
  value(P, "removeEventListener", removeListener);
  win.addEventListener = addListener;
  win.removeEventListener = removeListener;

  class Event {
    constructor(type, init = {}) {
      this.type = String(type);
      this.bubbles = !!init.bubbles;
      this.cancelable = !!init.cancelable;
      this.composed = !!init.composed;
      this.defaultPrevented = false;
      this.target = null;
      this.currentTarget = null;
      this.eventPhase = 0;
      this.timeStamp = F.now();
      this.isTrusted = false;
      this._stop = false;
      this._stopNow = false;
    }
    preventDefault() { if (this.cancelable !== false) this.defaultPrevented = true; }
    stopPropagation() { this._stop = true; }
    stopImmediatePropagation() { this._stop = true; this._stopNow = true; }
    composedPath() { return this._path || []; }
    get returnValue() { return !this.defaultPrevented; }
    set returnValue(v) { if (!v) this.preventDefault(); }
  }
  class CustomEvent extends Event { constructor(type, init = {}) { super(type, init); this.detail = init.detail ?? null; } }
  win.Event = Event;
  win.CustomEvent = CustomEvent;
  for (const name of ["MouseEvent", "KeyboardEvent", "InputEvent", "FocusEvent", "UIEvent", "PointerEvent", "SubmitEvent", "TouchEvent", "WheelEvent", "ErrorEvent", "MessageEvent", "ProgressEvent", "AnimationEvent", "TransitionEvent"])
    win[name] = class extends Event { constructor(type, init = {}) { super(type, init); Object.assign(this, init); } };

  const inlineHandler = (target, type) => {
    if (target === win || typeof target.getAttribute !== "function") return null;
    const code = target.getAttribute("on" + type);
    if (!code) return null;
    try { return new Function("event", code); } catch (e) { F.error(e); return null; }
  };
  const callListeners = (target, event, capture) => {
    const l = listenersOf(target)[event.type];
    event.currentTarget = target;
    if (!capture) {
      const inline = target["on" + event.type];
      const fn = typeof inline === "function" ? inline : inlineHandler(target, event.type);
      if (fn) {
        try { if (fn.call(target, event) === false) event.preventDefault(); } catch (e) { F.error(e); }
      }
    }
    if (!l) return;
    for (const entry of [...l]) {
      if (entry.capture !== capture && target !== event.target) continue;
      if (entry.once) removeListener.call(target, event.type, entry.fn);
      try {
        if (typeof entry.fn === "function") entry.fn.call(target, event);
        else if (entry.fn && typeof entry.fn.handleEvent === "function") entry.fn.handleEvent(event);
      } catch (e) { F.error(e); }
      if (event._stopNow) break;
    }
  };
  const dispatchEvent = function (event) {
    event.target = this;
    const path = [];
    for (let n = this; n; n = n.parentNode) path.push(n);
    if (this !== win && (this === doc || path[path.length - 1] === doc)) path.push(win);
    event._path = path;
    for (let i = path.length - 1; i > 0 && !event._stop; i--) { event.eventPhase = 1; callListeners(path[i], event, true); }
    for (let i = 0; i < path.length && !event._stop; i++) {
      event.eventPhase = i === 0 ? 2 : 3;
      callListeners(path[i], event, false);
      if (!event.bubbles) break;
    }
    event.currentTarget = null;
    return !event.defaultPrevented;
  };
  for (const type of ["click", "input", "change", "submit", "keydown", "keyup", "keypress", "load", "error", "focus", "blur", "mousedown", "mouseup", "mouseover", "mouseout", "dblclick", "reset", "scroll", "readystatechange"]) {
    const key = Symbol(type);
    def(P, "on" + type, function () { return this[key] || null; }, function (fn) { this[key] = fn; if (fn) F.listen(this, type); });
  }
  value(P, "dispatchEvent", dispatchEvent);
  win.dispatchEvent = dispatchEvent;
  const dispatch = (node, type, extra) => {
    const bubbles = !["focus", "blur", "load", "scroll", "mouseenter", "mouseleave"].includes(type);
    const e = new (type === "click" ? win.MouseEvent : Event)(type, { bubbles, cancelable: true });
    e.isTrusted = true;
    if (type === "click") { e.button = 0; e.which = 1; e.detail = 1; }
    if (extra) Object.assign(e, extra);
    return node.dispatchEvent(e);
  };
  F.dispatch = (node, type) => dispatch(node, type);

  const timers = new Map();
  let nextTimer = 1;
  const addTimer = (fn, ms, args, repeat) => {
    const id = nextTimer++;
    ms = Math.max(0, Number(ms) || 0);
    timers.set(id, { fn, args, due: F.now() + ms, every: repeat ? Math.max(ms, 10) : 0 });
    return id;
  };
  win.setTimeout = (fn, ms, ...args) => addTimer(fn, ms, args, false);
  win.setInterval = (fn, ms, ...args) => addTimer(fn, ms, args, true);
  win.clearTimeout = win.clearInterval = (id) => { timers.delete(id); };
  win.requestAnimationFrame = (fn) => addTimer(() => fn(F.now()), 16, [], false);
  win.cancelAnimationFrame = win.clearTimeout;
  win.requestIdleCallback = (fn) => addTimer(() => fn({ didTimeout: false, timeRemaining: () => 10 }), 1, [], false);
  win.cancelIdleCallback = win.clearTimeout;
  win.queueMicrotask = (fn) => Promise.resolve().then(fn);
  F.runTimers = (now) => {
    for (const [id, t] of [...timers]) {
      if (t.due > now || !timers.has(id)) continue;
      if (t.every) t.due = now + t.every; else timers.delete(id);
      try { if (typeof t.fn === "function") t.fn(...t.args); else (0, eval)(String(t.fn)); } catch (e) { F.error(e); }
    }
    let next = Infinity;
    for (const t of timers.values()) if (t.due < next) next = t.due;
    return next;
  };

  const parseUrl = (href) => {
    const m = /^([a-z][a-z0-9+.-]*:)\/\/([^/?#:]*)(?::(\d+))?([^?#]*)(\?[^#]*)?(#.*)?$/i.exec(href) || [];
    const protocol = (m[1] || "").toLowerCase();
    const hostname = m[2] || "";
    const port = m[3] || "";
    return { href, protocol, hostname, port, host: hostname + (port ? ":" + port : ""), pathname: m[4] || "/", search: m[5] || "", hash: m[6] || "", origin: protocol + "//" + hostname + (port ? ":" + port : "") };
  };
  class URLSearchParams {
    constructor(init = "") {
      this._list = [];
      if (typeof init === "string") {
        for (const part of init.replace(/^\?/, "").split("&")) {
          if (!part) continue;
          const i = part.indexOf("=");
          const dec = (s) => { try { return decodeURIComponent(s.replace(/\+/g, " ")); } catch (e) { return s; } };
          this._list.push(i < 0 ? [dec(part), ""] : [dec(part.slice(0, i)), dec(part.slice(i + 1))]);
        }
      } else if (init && typeof init === "object") {
        for (const [k, v] of Array.isArray(init) ? init : Object.entries(init)) this._list.push([String(k), String(v)]);
      }
    }
    get(k) { const e = this._list.find((x) => x[0] === k); return e ? e[1] : null; }
    getAll(k) { return this._list.filter((x) => x[0] === k).map((x) => x[1]); }
    has(k) { return this._list.some((x) => x[0] === k); }
    set(k, v) { this.delete(k); this._list.push([k, String(v)]); }
    append(k, v) { this._list.push([k, String(v)]); }
    delete(k) { this._list = this._list.filter((x) => x[0] !== k); }
    forEach(fn) { this._list.forEach(([k, v]) => fn(v, k, this)); }
    entries() { return this._list[Symbol.iterator](); }
    keys() { return this._list.map((x) => x[0])[Symbol.iterator](); }
    values() { return this._list.map((x) => x[1])[Symbol.iterator](); }
    [Symbol.iterator]() { return this.entries(); }
    toString() { return this._list.map(([k, v]) => encodeURIComponent(k) + "=" + encodeURIComponent(v)).join("&"); }
  }
  class URL {
    constructor(href, base) {
      const full = base ? F.resolveFrom(String(base), String(href)) : String(href);
      if (!/^[a-z][a-z0-9+.-]*:/i.test(full)) throw new TypeError("Invalid URL: " + href);
      Object.assign(this, parseUrl(full));
      this.searchParams = new URLSearchParams(this.search);
    }
    toString() { return this.href; }
    toJSON() { return this.href; }
  }
  win.URL = URL;
  win.URLSearchParams = URLSearchParams;

  const location = {};
  for (const k of ["protocol", "hostname", "port", "host", "pathname", "search", "hash", "origin"])
    def(location, k, () => parseUrl(F.getUrl())[k], (v) => {
      if (k === "hash") { const u = F.getUrl().replace(/#.*$/, ""); F.setUrl(u + (String(v).startsWith("#") ? v : "#" + v)); }
      else if (k === "search") F.navigate(F.getUrl().replace(/[?#].*$/, "") + (String(v).startsWith("?") ? v : "?" + v));
    });
  def(location, "href", () => F.getUrl(), (v) => F.navigate(F.resolve(String(v))));
  location.assign = (v) => F.navigate(F.resolve(String(v)));
  location.replace = location.assign;
  location.reload = () => F.navigate(F.getUrl());
  location.toString = () => F.getUrl();
  def(win, "location", () => location, (v) => F.navigate(F.resolve(String(v))));
  def(doc, "location", () => location, (v) => F.navigate(F.resolve(String(v))));
  def(doc, "URL", () => F.getUrl());
  def(doc, "documentURI", () => F.getUrl());
  def(doc, "baseURI", () => F.getUrl());
  def(doc, "domain", () => parseUrl(F.getUrl()).hostname);
  doc.referrer = "";

  const historyStack = [];
  win.history = {
    get length() { return historyStack.length + 1; },
    state: null,
    pushState(state, title, url) { this.state = state; historyStack.push(F.getUrl()); if (url != null) F.setUrl(F.resolve(String(url))); },
    replaceState(state, title, url) { this.state = state; if (url != null) F.setUrl(F.resolve(String(url))); },
    back() { F.back(); }, forward() {}, go() {},
    scrollRestoration: "auto",
  };

  win.navigator = {
    userAgent: "Mozilla/5.0 (X11; flint x86_64) AppleWebKit/537.36 (KHTML, like Gecko) flint/1.0 Safari/537.36",
    appName: "Netscape", appVersion: "5.0", platform: "flint", vendor: "vinbid", product: "Gecko",
    language: "en-US", languages: ["en-US", "en"], onLine: true, cookieEnabled: true, hardwareConcurrency: F.cores,
    maxTouchPoints: 0, doNotTrack: "1", webdriver: false,
    sendBeacon: () => true,
    clipboard: { writeText: () => Promise.resolve(), readText: () => Promise.resolve("") },
    serviceWorker: { register: () => Promise.reject(new Error("no service workers")), ready: new Promise(() => {}) },
    geolocation: { getCurrentPosition: (ok, fail) => fail && fail({ code: 1, message: "not available" }) },
    mediaDevices: undefined,
  };
  win.screen = { width: F.screenWidth, height: F.screenHeight, availWidth: F.screenWidth, availHeight: F.screenHeight, colorDepth: 24, pixelDepth: 24, orientation: { type: "landscape-primary", angle: 0 } };
  win.innerWidth = win.outerWidth = F.viewWidth;
  win.innerHeight = win.outerHeight = F.viewHeight;
  win.devicePixelRatio = 1;
  win.scrollX = win.scrollY = win.pageXOffset = win.pageYOffset = 0;
  win.scrollTo = win.scrollBy = win.scroll = () => {};
  win.focus = win.blur = win.print = win.stop = () => {};
  win.open = (url) => { if (url) F.navigate(F.resolve(String(url))); return null; };
  win.close = () => {};
  win.postMessage = () => {};
  win.name = "";
  win.closed = false;
  win.isSecureContext = F.getUrl().startsWith("https:");
  win.origin = parseUrl(F.getUrl()).origin;
  win.alert = (msg) => F.alert(String(msg === undefined ? "" : msg));
  win.confirm = (msg) => { F.alert(String(msg)); return true; };
  win.prompt = (msg, def) => { F.alert(String(msg)); return def === undefined ? null : String(def); };
  win.getComputedStyle = (el) => {
    const s = el.style;
    return new Proxy({}, { get(_, p) { if (p === "getPropertyValue") return (k) => s.getPropertyValue(k); const v = s[p]; if (v) return v; if (p === "display") return el.hidden ? "none" : "block"; if (p === "visibility") return "visible"; return ""; } });
  };
  win.matchMedia = (q) => ({ matches: /prefers-color-scheme:\s*light|min-width:\s*\d/.test(q) && !/max-width/.test(q), media: q, onchange: null, addListener() {}, removeListener() {}, addEventListener() {}, removeEventListener() {} });
  const perfStart = F.now();
  win.performance = { now: () => F.now() - perfStart, timeOrigin: Date.now(), mark() {}, measure() {}, getEntriesByType: () => [], getEntriesByName: () => [], timing: { navigationStart: Date.now() } };

  class Storage {
    constructor() { Object.defineProperty(this, "_m", { value: new Map() }); }
    get length() { return this._m.size; }
    key(i) { return [...this._m.keys()][i] ?? null; }
    getItem(k) { k = String(k); return this._m.has(k) ? this._m.get(k) : null; }
    setItem(k, v) { this._m.set(String(k), String(v)); }
    removeItem(k) { this._m.delete(String(k)); }
    clear() { this._m.clear(); }
  }
  win.Storage = Storage;
  win.localStorage = new Storage();
  win.sessionStorage = new Storage();

  let cookies = "";
  def(doc, "cookie", () => cookies, (v) => {
    const pair = String(v).split(";")[0];
    const name = pair.split("=")[0].trim();
    const map = new Map(cookies.split("; ").filter(Boolean).map((c) => [c.split("=")[0], c]));
    map.set(name, pair.trim());
    cookies = [...map.values()].join("; ");
  });

  const b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  win.btoa = (s) => {
    s = String(s); let out = "";
    for (let i = 0; i < s.length; i += 3) {
      const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
      if (a > 255 || b > 255 || c > 255) throw new Error("btoa: character out of range");
      const n = (a << 16) | ((b || 0) << 8) | (c || 0);
      out += b64[n >> 18 & 63] + b64[n >> 12 & 63] + (i + 1 < s.length ? b64[n >> 6 & 63] : "=") + (i + 2 < s.length ? b64[n & 63] : "=");
    }
    return out;
  };
  win.atob = (s) => {
    s = String(s).replace(/[\s=]/g, ""); let out = "", bits = 0, acc = 0;
    for (const ch of s) { const v = b64.indexOf(ch); if (v < 0) continue; acc = (acc << 6) | v; bits += 6; if (bits >= 8) { bits -= 8; out += String.fromCharCode((acc >> bits) & 255); } }
    return out;
  };
  win.TextEncoder = class { encode(s) { const b = unescape(encodeURIComponent(String(s))); return Uint8Array.from(b, (c) => c.charCodeAt(0)); } };
  win.TextDecoder = class { decode(a) { if (!a) return ""; let s = ""; for (const x of new Uint8Array(a.buffer || a)) s += String.fromCharCode(x); try { return decodeURIComponent(escape(s)); } catch (e) { return s; } } };
  win.structuredClone = (v) => JSON.parse(JSON.stringify(v));

  class Headers {
    constructor(init) { this._m = new Map(); if (init) for (const [k, v] of init instanceof Headers ? init._m : Object.entries(init)) this._m.set(k.toLowerCase(), String(v)); }
    get(k) { return this._m.get(String(k).toLowerCase()) ?? null; }
    set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); }
    append(k, v) { this.set(k, v); }
    has(k) { return this._m.has(String(k).toLowerCase()); }
    delete(k) { this._m.delete(String(k).toLowerCase()); }
    forEach(fn) { this._m.forEach((v, k) => fn(v, k, this)); }
    entries() { return this._m.entries(); }
    [Symbol.iterator]() { return this._m.entries(); }
  }
  class Response {
    constructor(body, init = {}) {
      this._body = body == null ? "" : String(body);
      this.status = init.status ?? 200;
      this.statusText = init.statusText ?? "";
      this.ok = this.status >= 200 && this.status < 300;
      this.headers = new Headers(init.headers);
      this.url = init.url || "";
      this.redirected = false;
      this.type = "basic";
      this.bodyUsed = false;
    }
    text() { this.bodyUsed = true; return Promise.resolve(this._body); }
    json() { this.bodyUsed = true; return new Promise((ok) => ok(JSON.parse(this._body))); }
    arrayBuffer() { return Promise.resolve(new TextEncoder().encode(this._body).buffer); }
    blob() { return Promise.resolve({ size: this._body.length, type: this.headers.get("content-type") || "", text: () => Promise.resolve(this._body) }); }
    clone() { return new Response(this._body, { status: this.status, statusText: this.statusText, headers: this.headers, url: this.url }); }
  }
  win.Headers = Headers;
  win.Response = Response;
  win.Request = class { constructor(url, init = {}) { this.url = F.resolve(String(url)); this.method = (init.method || "GET").toUpperCase(); this.headers = new Headers(init.headers); this.body = init.body; } };
  const request = (method, url, body) => {
    const r = F.http(method, F.resolve(String(url)), body == null ? null : String(body));
    if (!r || r.error) throw new TypeError("Failed to fetch " + url + (r ? ": " + r.error : ""));
    return r;
  };
  win.fetch = (input, init = {}) => new Promise((ok, fail) => {
    setTimeout(() => {
      try {
        const url = typeof input === "string" ? input : input.url || String(input);
        const method = (init.method || (input && input.method) || "GET").toUpperCase();
        const r = request(method, url, init.body);
        ok(new Response(r.body, { status: r.status, headers: { "content-type": r.type }, url: r.url }));
      } catch (e) { fail(e); }
    }, 0);
  });
  class AbortSignal {
    constructor() { this.aborted = false; this.reason = undefined; this.onabort = null; this._l = []; }
    addEventListener(t, fn) { if (t === "abort") this._l.push(fn); }
    removeEventListener(t, fn) { this._l = this._l.filter((x) => x !== fn); }
    throwIfAborted() { if (this.aborted) throw this.reason; }
    _abort(reason) {
      if (this.aborted) return;
      this.aborted = true;
      this.reason = reason === undefined ? new Error("The operation was aborted") : reason;
      const e = { type: "abort", target: this };
      if (typeof this.onabort === "function") this.onabort(e);
      this._l.forEach((fn) => { try { fn(e); } catch (err) { F.error(err); } });
    }
    static abort(reason) { const s = new AbortSignal(); s._abort(reason); return s; }
    static timeout(ms) { const s = new AbortSignal(); setTimeout(() => s._abort(new Error("timeout")), ms); return s; }
    static any(list) { const s = new AbortSignal(); for (const x of list) { if (x.aborted) s._abort(x.reason); else x.addEventListener("abort", () => s._abort(x.reason)); } return s; }
  }
  win.AbortSignal = AbortSignal;
  win.AbortController = class { constructor() { this.signal = new AbortSignal(); } abort(reason) { this.signal._abort(reason); } };
  const pad2 = (n) => String(n).padStart(2, "0");
  const groupDigits = (text) => text.replace(/\B(?=(\d{3})+(?!\d))/g, ",");
  win.Intl = {
    NumberFormat: class {
      constructor(locale, options = {}) { this.o = options; }
      format(n) {
        n = Number(n);
        const o = this.o;
        if (o.style === "percent") n *= 100;
        const max = o.maximumFractionDigits ?? (o.style === "currency" ? 2 : 3);
        const min = o.minimumFractionDigits ?? (o.style === "currency" ? 2 : 0);
        let text = Math.abs(n).toFixed(max);
        if (text.includes(".")) text = text.replace(/0+$/, "").replace(/\.$/, "");
        let [whole, frac = ""] = text.split(".");
        while (frac.length < min) frac += "0";
        let out = (o.useGrouping === false ? whole : groupDigits(whole)) + (frac ? "." + frac : "");
        if (o.style === "currency") out = (o.currency === "EUR" ? "\u20ac" : o.currency === "GBP" ? "\u00a3" : "$") + out;
        if (o.style === "percent") out += "%";
        return (n < 0 ? "-" : "") + out;
      }
      formatToParts(n) { return [{ type: "integer", value: this.format(n) }]; }
      resolvedOptions() { return { locale: "en-US", ...this.o }; }
      static supportedLocalesOf(l) { return [].concat(l || []); }
    },
    DateTimeFormat: class {
      constructor(locale, options = {}) { this.o = options; }
      format(d) {
        d = d === undefined ? new Date() : new Date(d);
        const months = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"];
        const o = this.o;
        if (o.timeStyle || o.hour) return pad2(d.getHours()) + ":" + pad2(d.getMinutes());
        if (o.month === "long" || o.dateStyle === "long") return months[d.getMonth()] + " " + d.getDate() + ", " + d.getFullYear();
        if (o.month === "short" || o.dateStyle === "medium") return months[d.getMonth()].slice(0, 3) + " " + d.getDate() + ", " + d.getFullYear();
        return (d.getMonth() + 1) + "/" + d.getDate() + "/" + d.getFullYear();
      }
      formatToParts(d) { return [{ type: "literal", value: this.format(d) }]; }
      resolvedOptions() { return { locale: "en-US", timeZone: "UTC", calendar: "gregory", numberingSystem: "latn", ...this.o }; }
      static supportedLocalesOf(l) { return [].concat(l || []); }
    },
    Collator: class { constructor(l, o = {}) { this.o = o; } compare(a, b) { a = String(a); b = String(b); if (this.o.sensitivity === "base") { a = a.toLowerCase(); b = b.toLowerCase(); } return a < b ? -1 : a > b ? 1 : 0; } resolvedOptions() { return { locale: "en-US" }; } },
    PluralRules: class { select(n) { return Number(n) === 1 ? "one" : "other"; } resolvedOptions() { return { locale: "en-US" }; } },
    RelativeTimeFormat: class { format(v, unit) { v = Number(v); const u = String(unit).replace(/s$/, ""); const a = Math.abs(v); const w = a + " " + u + (a === 1 ? "" : "s"); return v < 0 ? w + " ago" : "in " + w; } },
    ListFormat: class { format(list) { list = [...list]; return list.length < 2 ? list.join("") : list.slice(0, -1).join(", ") + " and " + list[list.length - 1]; } },
    Segmenter: class { segment(text) { return [...String(text)].map((segment, index) => ({ segment, index, input: text })); } },
    getCanonicalLocales: (l) => [].concat(l || []),
  };
  win.XMLHttpRequest = class {
    constructor() { this.readyState = 0; this.status = 0; this.responseText = ""; this.response = ""; this.responseType = ""; this._h = {}; this.onload = null; this.onerror = null; this.onreadystatechange = null; this._l = {}; }
    open(method, url) { this._m = String(method).toUpperCase(); this._u = url; this.readyState = 1; }
    setRequestHeader(k, v) { this._h[k] = v; }
    getResponseHeader(k) { return String(k).toLowerCase() === "content-type" ? this._type || null : null; }
    getAllResponseHeaders() { return this._type ? "content-type: " + this._type + "\r\n" : ""; }
    addEventListener(t, fn) { (this._l[t] = this._l[t] || []).push(fn); }
    removeEventListener() {}
    abort() {}
    _fire(t) { const e = { type: t, target: this }; if (typeof this["on" + t] === "function") this["on" + t](e); (this._l[t] || []).forEach((fn) => fn.call(this, e)); }
    send(body) {
      setTimeout(() => {
        try {
          const r = request(this._m, this._u, body);
          this.status = r.status; this._type = r.type; this.responseText = r.body;
          this.response = this.responseType === "json" ? (() => { try { return JSON.parse(r.body); } catch (e) { return null; } })() : r.body;
          this.readyState = 4; this.responseURL = r.url;
          this._fire("readystatechange"); this._fire("load"); this._fire("loadend");
        } catch (e) { this.readyState = 4; this._fire("readystatechange"); this._fire("error"); this._fire("loadend"); }
      }, 0);
    }
  };
  const noopObserver = class { constructor(cb) { this.cb = cb; } observe() {} unobserve() {} disconnect() {} takeRecords() { return []; } };
  win.MutationObserver = noopObserver;
  win.ResizeObserver = noopObserver;
  win.PerformanceObserver = noopObserver;
  win.IntersectionObserver = class {
    constructor(cb) { this.cb = cb; }
    observe(el) { setTimeout(() => { try { this.cb([{ target: el, isIntersecting: true, intersectionRatio: 1, boundingClientRect: el.getBoundingClientRect() }], this); } catch (e) { F.error(e); } }, 0); }
    unobserve() {} disconnect() {} takeRecords() { return []; }
  };
  win.customElements = { define() {}, get() { return undefined; }, whenDefined: () => Promise.resolve() };
  win.Image = function (w, h) { const img = doc.createElement("img"); if (w) img.setAttribute("width", w); if (h) img.setAttribute("height", h); return img; };
  win.Audio = function () { return doc.createElement("audio"); };
  win.CSS = { supports: () => false, escape: (s) => String(s).replace(/[^\w-]/g, (c) => "\\" + c) };

  value(doc, "getElementById", function (id) { id = String(id); let found = null; walk(this, (e) => { if (e.getAttribute("id") === id) { found = e; return false; } }); return found; });
  value(doc, "getElementsByName", function (name) { return this.querySelectorAll("[name=\"" + String(name).replace(/"/g, "") + "\"]"); });
  value(doc, "createElement", (tag) => F.create(1, String(tag)));
  value(doc, "createElementNS", (ns, tag) => F.create(1, String(tag)));
  value(doc, "createTextNode", (text) => F.create(3, String(text)));
  value(doc, "createComment", (text) => F.create(8, String(text)));
  value(doc, "createDocumentFragment", () => F.create(11, ""));
  value(doc, "createEvent", () => new Event(""));
  value(doc, "createRange", () => ({ selectNodeContents() {}, setStart() {}, setEnd() {}, collapse() {}, createContextualFragment(html) { const t = F.create(1, "div"); t.innerHTML = html; const f = F.create(11, ""); while (t.firstChild) f.appendChild(t.firstChild); return f; }, getBoundingClientRect: P.getBoundingClientRect }));
  value(doc, "importNode", (n, deep) => n.cloneNode(!!deep));
  value(doc, "adoptNode", (n) => n);
  value(doc, "hasFocus", () => true);
  value(doc, "execCommand", () => false);
  value(doc, "getSelection", () => ({ toString: () => "", removeAllRanges() {}, addRange() {}, rangeCount: 0 }));
  win.getSelection = doc.getSelection;
  value(doc, "write", (...parts) => F.write(parts.join("")));
  value(doc, "writeln", (...parts) => F.write(parts.join("") + "\n"));
  value(doc, "open", () => doc);
  value(doc, "close", () => {});
  def(doc, "documentElement", function () { return elems(this).find((e) => e.localName === "html") || null; });
  def(doc, "head", function () { return this.querySelector("head"); });
  def(doc, "body", function () { return this.querySelector("body"); });
  def(doc, "scrollingElement", function () { return this.documentElement; });
  def(doc, "forms", function () { return this.querySelectorAll("form"); });
  def(doc, "images", function () { return this.querySelectorAll("img"); });
  def(doc, "links", function () { return this.querySelectorAll("a[href]"); });
  def(doc, "scripts", function () { return this.querySelectorAll("script"); });
  def(doc, "activeElement", function () { return this.body; });
  def(doc, "currentScript", () => F.currentScript());
  def(doc, "defaultView", () => win);
  def(doc, "compatMode", () => "CSS1Compat");
  def(doc, "characterSet", () => "UTF-8");
  def(doc, "charset", () => "UTF-8");
  def(doc, "contentType", () => "text/html");
  def(doc, "hidden", () => false);
  def(doc, "visibilityState", () => "visible");
  def(doc, "fonts", () => ({ ready: Promise.resolve(), load: () => Promise.resolve([]), check: () => true, add() {} }));
  def(doc, "styleSheets", () => []);
  doc.readyState = "loading";
  def(doc, "title", function () { const t = this.querySelector("title"); return t ? t.textContent.trim() : ""; }, function (v) {
    let t = this.querySelector("title");
    if (!t) { t = F.create(1, "title"); const h = this.head; if (h) h.appendChild(t); }
    t.textContent = String(v);
  });
  const makeDocument = (title) => {
    const html = F.create(1, "html");
    const head = F.create(1, "head");
    const body = F.create(1, "body");
    html.appendChild(head);
    html.appendChild(body);
    if (title !== undefined) { const t = F.create(1, "title"); t.textContent = String(title); head.appendChild(t); }
    const other = {
      nodeType: 9, nodeName: "#document", documentElement: html, head, body, readyState: "complete", defaultView: null,
      location: null, cookie: "", characterSet: "UTF-8", compatMode: "CSS1Compat", contentType: "text/html",
      createElement: (tag) => F.create(1, String(tag)), createElementNS: (ns, tag) => F.create(1, String(tag)),
      createTextNode: (text) => F.create(3, String(text)), createComment: (text) => F.create(8, String(text)),
      createDocumentFragment: () => F.create(11, ""), importNode: (n, deep) => n.cloneNode(!!deep), adoptNode: (n) => n,
      querySelector: (sel) => html.matches(sel) ? html : html.querySelector(sel), querySelectorAll: (sel) => html.querySelectorAll(sel),
      getElementById: (id) => { let found = null; walk(html, (e) => { if (e.getAttribute("id") === String(id)) { found = e; return false; } }); return found; },
      getElementsByTagName: (tag) => html.getElementsByTagName(tag), getElementsByClassName: (c) => html.getElementsByClassName(c),
      addEventListener() {}, removeEventListener() {}, createEvent: () => new Event(""),
      get title() { const t = head.querySelector("title"); return t ? t.textContent : ""; },
    };
    other.implementation = implementation;
    other.ownerDocument = null;
    return other;
  };
  const implementation = { createHTMLDocument: (title) => makeDocument(title), createDocument: () => makeDocument(), hasFeature: () => true, createDocumentType: () => null };
  def(doc, "implementation", () => implementation);
  win.DOMParser = class {
    parseFromString(text) {
      const other = makeDocument();
      const holder = F.create(1, "div");
      holder.innerHTML = String(text);
      const html = holder.querySelector("html");
      if (html) {
        const head = html.querySelector("head");
        const body = html.querySelector("body");
        if (head) while (head.firstChild) other.head.appendChild(head.firstChild);
        if (body) while (body.firstChild) other.body.appendChild(body.firstChild);
        else while (html.firstChild) other.body.appendChild(html.firstChild);
      } else {
        while (holder.firstChild) other.body.appendChild(holder.firstChild);
      }
      return other;
    }
  };

  let importMap = { imports: {}, scopes: {} };
  F.setImportMap = (text) => { try { const m = JSON.parse(text); importMap = { imports: m.imports || {}, scopes: m.scopes || {} }; } catch (e) { F.error(e); } };
  F.importMap = (name) => {
    const imports = importMap.imports;
    if (Object.prototype.hasOwnProperty.call(imports, name)) return imports[name];
    let best = null;
    for (const key of Object.keys(imports)) if (key.endsWith("/") && name.startsWith(key) && (!best || key.length > best.length)) best = key;
    return best ? imports[best] + name.slice(best.length) : null;
  };
  F.finishLoad = () => {
    doc.readyState = "interactive";
    dispatch(doc, "readystatechange");
    const ready = new Event("DOMContentLoaded", { bubbles: true });
    doc.dispatchEvent(ready);
    doc.readyState = "complete";
    dispatch(doc, "readystatechange");
    const load = new Event("load");
    load.target = doc;
    callListeners(win, load, false);
    const body = doc.body;
    if (body) { const code = body.getAttribute("onload"); if (code) { try { new Function("event", code).call(win, load); } catch (e) { F.error(e); } } }
  };
})();
