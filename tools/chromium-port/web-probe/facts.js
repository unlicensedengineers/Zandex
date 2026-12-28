// Everything a page can tell about the browser it runs in, as one flat object
// (probe.py --facts; compare two runs with facts_diff.py). Nothing leaves the
// page.
(async () => {
  const out = {};
  const put = async (name, f) => {
    try {
      let v = await Promise.race([Promise.resolve().then(f), new Promise((_, no) => setTimeout(() => no(new Error('no answer in 6 s')), 6000))]);
      out[name] = v === undefined ? 'undefined' : v;
    } catch (e) { out[name] = 'THROWS ' + e.name + ': ' + String(e.message).slice(0, 160); }
  };
  const hash = s => { let h = 2166136261; for (let i = 0; i < s.length; ++i) h = Math.imul(h ^ s.charCodeAt(i), 16777619); return (h >>> 0).toString(16); };
  const names = o => { const s = new Set(); for (; o && o !== Object.prototype; o = Object.getPrototypeOf(o)) Object.getOwnPropertyNames(o).forEach(n => s.add(n)); return [...s].sort(); };

  await put('names.window', () => names(window));
  await put('names.navigator', () => names(navigator));
  await put('names.document', () => names(document));
  for (const n of names(navigator)) {
    let v; try { v = navigator[n]; } catch (e) { v = 'THROWS ' + e.name; }
    if (v === null || ['string', 'number', 'boolean'].includes(typeof v)) out['navigator.' + n] = v;
  }
  await put('navigator.languages', () => [...navigator.languages]);
  await put('plugins', () => [...navigator.plugins].map(p => p.name + '|' + p.filename));
  await put('uaData', () => navigator.userAgentData.getHighEntropyValues(['architecture', 'bitness', 'model', 'platformVersion', 'fullVersionList', 'wow64', 'formFactors']).then(JSON.stringify));
  await put('connection', () => { const c = navigator.connection; return [c.effectiveType, c.rtt, c.downlink, c.saveData, c.type].join(); });
  await put('chrome', () => names(window.chrome || {}));
  for (const n of ['width', 'height', 'availWidth', 'availHeight', 'availLeft', 'availTop', 'colorDepth', 'pixelDepth', 'isExtended']) out['screen.' + n] = screen[n];
  await put('screen.orientation', () => screen.orientation.type);
  await put('window', () => ['innerWidth', 'innerHeight', 'outerWidth', 'outerHeight', 'screenX', 'screenY', 'devicePixelRatio', 'isSecureContext', 'crossOriginIsolated'].map(n => n + '=' + window[n]));
  await put('page', () => ['visible=' + document.visibilityState, 'focus=' + document.hasFocus()]);
  for (const q of ['(hover: hover)', '(any-hover: hover)', '(pointer: fine)', '(any-pointer: fine)', '(prefers-color-scheme: dark)', '(prefers-reduced-motion: reduce)', '(color-gamut: srgb)', '(color-gamut: p3)', '(dynamic-range: high)', '(forced-colors: active)', '(update: fast)'])
    out['media ' + q] = matchMedia(q).matches;

  for (const n of ['notifications', 'geolocation', 'camera', 'microphone', 'persistent-storage', 'midi', 'background-sync', 'clipboard-read', 'accelerometer', 'gyroscope', 'magnetometer', 'payment-handler', 'storage-access', 'local-fonts', 'window-management', 'screen-wake-lock', 'idle-detection'])
    await put('permission ' + n, () => navigator.permissions.query({ name: n }).then(r => r.state));
  await put('Notification.permission', () => Notification.permission);
  await put('devices', () => navigator.mediaDevices.enumerateDevices().then(d => d.map(x => x.kind)));
  await put('storage', () => navigator.storage.estimate().then(e => 'quota GiB ' + (e.quota / 2 ** 30).toFixed(0)));
  await put('battery', () => navigator.getBattery().then(b => [b.charging, b.level, b.chargingTime].join()));
  await put('keyboard', () => navigator.keyboard.getLayoutMap().then(m => m.size));
  await put('voices', async () => { speechSynthesis.getVoices(); await new Promise(r => setTimeout(r, 1500)); return speechSynthesis.getVoices().length; });
  await put('webgpu', () => navigator.gpu ? navigator.gpu.requestAdapter().then(a => a ? a.info.vendor + ' ' + a.info.architecture : 'no adapter') : 'absent');
  await put('gamepads', () => navigator.getGamepads().length);
  await put('indexedDB', () => new Promise((yes, no) => { const r = indexedDB.open('facts'); r.onsuccess = () => yes('opens'); r.onerror = () => no(r.error); }));
  await put('caches', () => caches.open('facts').then(() => 'opens'));
  await put('locks', () => navigator.locks.request('facts', () => 'granted'));
  await put('cookies', () => { document.cookie = 'facts=1'; return document.cookie.includes('facts=1'); });
  await put('localStorage', () => { localStorage.facts = '1'; return localStorage.facts; });

  // Drawing and fonts.
  await put('canvas', () => {
    const c = document.createElement('canvas'); c.width = 300; c.height = 80; const g = c.getContext('2d');
    const blank = c.toDataURL();
    g.fillStyle = '#f60'; g.fillRect(100, 5, 80, 30); g.fillStyle = '#069'; g.font = '16px Arial'; g.fillText('Cwm fjord \u{1F603} bank', 4, 30);
    g.beginPath(); g.arc(200, 40, 25, 0, 7); g.fill(); const one = c.toDataURL(); const two = c.toDataURL();
    return [one !== blank ? 'draws' : 'BLANK', one === two ? 'stable' : 'UNSTABLE'].join();
  });
  await put('fonts', () => {
    const g = document.createElement('canvas').getContext('2d'); const have = [];
    const w = f => { g.font = '40px ' + f; return g.measureText('mmmwwwlli10').width; };
    const base = ['serif', 'sans-serif', 'monospace'].map(w);
    out['font widths'] = base.map(x => x.toFixed(2)).join();
    for (const f of ['Arial', 'Helvetica', 'Times New Roman', 'Courier New', 'Verdana', 'Georgia', 'Segoe UI', 'Roboto', 'Noto Sans', 'DejaVu Sans', 'Liberation Sans', 'Ubuntu', 'Inter', 'Arimo'])
      if (['serif', 'sans-serif', 'monospace'].some((b, i) => w('"' + f + '",' + b) !== base[i])) have.push(f);
    return have;
  });
  await put('emoji', () => { const g = document.createElement('canvas').getContext('2d'); g.font = '30px sans-serif'; g.fillText('\u{1F603}', 0, 35);
    const d = g.getImageData(0, 0, 45, 45).data; let colour = 0; for (let i = 0; i < d.length; i += 4) if (d[i] !== d[i + 2]) ++colour; return colour > 50 ? 'colour' : 'no colour'; });
  for (const kind of ['webgl', 'webgl2'])
    await put(kind, () => { const g = document.createElement('canvas').getContext(kind); if (!g) return 'none'; const d = g.getExtension('WEBGL_debug_renderer_info');
      return [d && g.getParameter(d.UNMASKED_VENDOR_WEBGL), d && g.getParameter(d.UNMASKED_RENDERER_WEBGL), g.getParameter(g.VERSION), g.getSupportedExtensions().length + ' extensions'].join(' | '); });
  await put('offscreen', () => { const c = new OffscreenCanvas(10, 10); c.getContext('2d').fillRect(0, 0, 5, 5); return c.convertToBlob().then(b => b.type); });

  // Sound and video.
  await put('audio', () => { const a = new AudioContext(); const r = [a.sampleRate, a.destination.maxChannelCount, a.state, 'base ' + a.baseLatency, 'out ' + a.outputLatency].join(); a.close(); return r; });
  await put('offline audio', async () => { const a = new OfflineAudioContext(1, 5000, 44100), o = a.createOscillator(), k = a.createDynamicsCompressor(); o.type = 'triangle'; o.frequency.value = 10000;
    o.connect(k); k.connect(a.destination); o.start(); const b = await a.startRendering(); return b.getChannelData(0).slice(4500).reduce((x, y) => x + Math.abs(y), 0); });
  for (const t of ['video/mp4; codecs="avc1.640028"', 'video/webm; codecs="vp9"', 'video/mp4; codecs="av01.0.08M.08"', 'video/mp4; codecs="hvc1.1.6.L93.B0"', 'audio/mp4; codecs="mp4a.40.2"', 'audio/webm; codecs="opus"', 'audio/mp4; codecs="ec-3"'])
    out['mse ' + t] = window.MediaSource ? MediaSource.isTypeSupported(t) : 'no MediaSource';
  for (const [n, c] of [['h264', 'video/mp4; codecs="avc1.640028"'], ['vp9', 'video/webm; codecs="vp09.00.40.08"'], ['av1', 'video/mp4; codecs="av01.0.08M.08"']])
    await put('decoding ' + n, () => navigator.mediaCapabilities.decodingInfo({ type: 'media-source', video: { contentType: c, width: 1920, height: 1080, bitrate: 5e6, framerate: 30 } }).then(i => [i.supported, i.smooth, i.powerEfficient].join()));
  for (const s of ['com.widevine.alpha', 'org.w3.clearkey'])
    await put('eme ' + s, () => navigator.requestMediaKeySystemAccess(s, [{ initDataTypes: ['cenc'], videoCapabilities: [{ contentType: 'video/webm; codecs="vp9"' }] }]).then(() => 'yes'));
  await put('webrtc', async () => { const p = new RTCPeerConnection(); p.createDataChannel('x'); const o = await p.createOffer(); await p.setLocalDescription(o);
    const seen = []; await new Promise(r => { p.onicecandidate = e => e.candidate ? seen.push(e.candidate.type) : r(); setTimeout(r, 3000); }); p.close(); return 'candidates ' + seen.join(); });

  // The engine, workers, clocks.
  await put('wasm', () => WebAssembly.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10, 10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11])) ? 'simd' : 'no simd');
  const run = (make, what) => put(what, () => new Promise((yes, no) => { const w = make(); w.onerror = e => no(new Error(e.message || 'worker error')); w.onmessage = e => yes(e.data); }));
  const code = 'postMessage([navigator.userAgent, navigator.platform, navigator.hardwareConcurrency, navigator.languages.join(), Intl.DateTimeFormat().resolvedOptions().timeZone, typeof OffscreenCanvas].join(" | "))';
  await run(() => new Worker(URL.createObjectURL(new Blob([code], { type: 'text/javascript' }))), 'worker (blob)');
  await put('eval', () => eval('1+1') + new Function('return 2')());
  await put('stack', () => { try { null.x; } catch (e) { return e.message + ' / ' + e.stack.split('\n').length + ' lines'; } });
  await put('stack depth', () => { let n = 0; const f = () => { ++n; f(); }; try { f(); } catch (e) { return e.name + (n > 5000 && n < 20000 ? ' usual depth' : ' depth ' + n); } });
  await put('native code', () => ['fetch', 'setTimeout', 'Date', 'getComputedStyle'].map(n => /\[native code\]/.test(Function.prototype.toString.call(window[n]))));
  await put('math', () => [Math.tan(-1e300), Math.exp(1), Math.sinh(1), Math.pow(Math.PI, -100), Math.acosh(1e300), Math.expm1(1), Math.log1p(10), Math.atanh(.5), Math.cbrt(100), Math.sin(1e22)].map(String));
  await put('numbers', () => [(1234567.891).toLocaleString(), (0.1 + 0.2).toString(), parseFloat('2.2250738585072014e-308'), (1.005).toFixed(2), (1e21).toString()]);
  await put('dates', () => { const d = new Date(Date.UTC(2026, 6, 1, 12)); return [d.toString(), d.toLocaleString(), new Date(2026, 0, 1).getTimezoneOffset(), new Date(2026, 6, 1).getTimezoneOffset(), Intl.DateTimeFormat().resolvedOptions().timeZone]; });
  await put('locale', () => JSON.stringify(Intl.DateTimeFormat().resolvedOptions()));
  await put('intl', () => ['calendar', 'collation', 'currency', 'numberingSystem', 'timeZone', 'unit'].map(k => k + ' ' + Intl.supportedValuesOf(k).length));
  await put('random', () => { const a = crypto.getRandomValues(new Uint32Array(4)); return new Set(a).size === 4 ? 'varies' : 'REPEATS'; });
  await put('subtle', async () => { const k = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, false, ['sign']); const d = await crypto.subtle.digest('SHA-256', new Uint8Array(3)); return k.privateKey.type + d.byteLength; });
  await put('clock step ms', () => { const s = new Set(); let last = performance.now(); for (let i = 0; i < 300000 && s.size < 50; ++i) { const t = performance.now(); if (t !== last) { s.add(+(t - last).toFixed(4)); last = t; } } return Math.min(...s); });
  await put('clock drift ms', async () => { const d = Date.now(), p = performance.now(); await new Promise(r => setTimeout(r, 2000)); return Math.round((Date.now() - d) - (performance.now() - p)); });
  await put('time origin off ms', () => Math.round(performance.timeOrigin + performance.now() - Date.now()));
  await put('frame ms', () => new Promise(r => { const t = []; const f = x => { t.push(x); t.length < 40 ? requestAnimationFrame(f) : r(Math.round((t[39] - t[9]) / 30)); }; requestAnimationFrame(f); }));
  await put('timer 10 ms', async () => { const t = performance.now(); for (let i = 0; i < 20; ++i) await new Promise(r => setTimeout(r, 10)); return Math.round((performance.now() - t) / 20); });
  await put('idle callback', () => new Promise(r => requestIdleCallback(d => r('timeout ' + d.didTimeout))));
  await put('memory', () => 'heap limit MiB ' + Math.round(performance.memory.jsHeapSizeLimit / 1048576));
  await put('navigation', () => { const n = performance.getEntriesByType('navigation')[0]; return ['nextHopProtocol=' + n.nextHopProtocol, 'ordered=' + (n.connectStart <= n.requestStart && n.requestStart <= n.responseStart && n.responseStart <= n.responseEnd)]; });
  return JSON.stringify(out);
})()
