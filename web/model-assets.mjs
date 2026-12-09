// Reconstitute ONNX models split to satisfy Cloudflare Pages' per-file limit.
// Cache complete, SHA-256 verified assets in origin-scoped IndexedDB.
const DB_NAME = 'voracle-model-cache';
const STORE = 'assets';
let manifestPromise;
let dbPromise;

function openCache() {
  if (typeof indexedDB === 'undefined') return Promise.resolve(null);
  dbPromise ??= new Promise(resolve => {
    try {
      const request = indexedDB.open(DB_NAME, 1);
      request.onupgradeneeded = () => request.result.createObjectStore(STORE);
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => resolve(null);
      request.onblocked = () => resolve(null);
    } catch { resolve(null); }
  });
  return dbPromise;
}

async function cached(key) {
  const db = await openCache();
  if (!db) return null;
  return new Promise(resolve => {
    try {
      const tx = db.transaction(STORE, 'readonly');
      const req = tx.objectStore(STORE).get(key);
      req.onsuccess = () => resolve(req.result instanceof ArrayBuffer ? req.result : null);
      req.onerror = () => resolve(null);
    } catch { resolve(null); }
  });
}

async function store(key, buffer) {
  const db = await openCache();
  if (!db) return;
  await new Promise(resolve => {
    try {
      const tx = db.transaction(STORE, 'readwrite');
      tx.objectStore(STORE).put(buffer, key);
      tx.oncomplete = resolve;
      tx.onerror = resolve; // Quota / private browsing: cache is optional.
      tx.onabort = resolve;
    } catch { resolve(); }
  });
}

async function valid(buffer, item) {
  if (!(buffer instanceof ArrayBuffer) || buffer.byteLength !== item.size) return false;
  if (!item.sha256 || !globalThis.crypto?.subtle) return false;
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', buffer));
  const hex = Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join('');
  return hex === item.sha256.toLowerCase();
}

export async function loadCatalog() {
  const response = await fetch(new URL('./assets/voices.json', import.meta.url));
  if (!response.ok) throw new Error('Voice catalog unavailable');
  return response.json();
}

export async function loadAsset(name) {
  manifestPromise ??= fetch(new URL('./assets/manifest.json', import.meta.url), {cache: 'no-store'}).then(response => {
    if (!response.ok) throw new Error('Model manifest unavailable: HTTP ' + response.status);
    return response.json();
  }).catch(error => { manifestPromise = null; throw error; });
  const manifest = await manifestPromise;
  const item = manifest[name];
  if (!item || !Array.isArray(item.parts)) throw new Error('Unknown asset ' + name);
  const key = name + ':' + item.sha256;
  const hit = await cached(key);
  if (hit && await valid(hit, item)) {
    console.info('[Voracle] Model cache hit:', name);
    return hit;
  }
  const output = new Uint8Array(item.size);
  let offset = 0;
  for (const part of item.parts) {
    const response = await fetch(new URL(encodeURIComponent(part), item.base_url || new URL('./assets/', import.meta.url)));
    if (!response.ok) throw new Error(part + ': HTTP ' + response.status);
    const bytes = new Uint8Array(await response.arrayBuffer());
    if (offset + bytes.length > output.length) throw new Error('Oversized model asset ' + name);
    output.set(bytes, offset);
    offset += bytes.length;
  }
  if (offset !== output.length) throw new Error('Incomplete model asset ' + name);
  if (!(await valid(output.buffer, item))) throw new Error('SHA-256 mismatch for ' + name);
  await store(key, output.buffer);
  console.info('[Voracle] Model downloaded and cached:', name);
  return output.buffer;
}
