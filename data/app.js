// --- CONFIG & PROTOCOL ---
const CHUNK_SIZE = 220;
const TYPE = {
  DATA: 0x01, ACK: 0x02, HEARTBEAT: 0x03, PROFILE: 0x04,
  GROUP_INVITE: 0x05, GROUP_MSG: 0x06, DATA_ENC: 0x07
};

// --- Testable helpers (pure / environment-agnostic) ---
function renderMarkdown(t) {
  return t.replace(/\*\*(.+?)\*\*/g, '<b>$1</b>').replace(/\*(.+?)\*/g, '<i>$1</i>');
}

function joinChunks(chunks) {
  const len = chunks.reduce((a,c)=>a+(c?c.byteLength:0),0);
  const u = new Uint8Array(len);
  let o=0; chunks.forEach(c=>{ if(c){ u.set(c,o); o+=c.byteLength; } });
  return u;
}

function sleep(ms){ return new Promise(r=>setTimeout(r,ms)); }
function byId(id){ if (typeof document === 'undefined') return null; return document.getElementById(id); }

// Expose helpers for Node tests
if (typeof module !== 'undefined' && module.exports) {
  module.exports = { renderMarkdown, joinChunks, CHUNK_SIZE, TYPE, sleep };
}

// --- The rest is browser-only and will be executed only in window context ---
if (typeof window !== 'undefined') {
  // --- STATE ---
  let idb;
  const DB_NAME = 'aether_idb_v32';
  const STORE_CHATS = 'chats';
  const STORE_AVATARS = 'avatars';

  // Cache API for Safari compatibility
  let cacheAPI;
  const CACHE_NAME = 'aether_cache_v1';

  // WebSQL for Safari fallback (deprecated but works in private mode)
  let webSQL;
  const WEBSQL_DB_NAME = 'aether_websql_v1';
  const WEBSQL_VERSION = '1.0';
  const WEBSQL_SIZE = 5 * 1024 * 1024; // 5MB

  let db = {
    me: { name: 'User', avatarStorage: null }, // {type, key} or {type: 'base64', data}
    contacts: {}, // { id: {name, avatarStorage} }
    groups: {},   // { id: {name, members:[]} }
    chats: {},    // lightweight index { id: {count} }
    network: {}   // { id: {rssi, snr, name, avatarStorage} }
  };

  let activeChatId = null;
  let currentTx = null;
  let rxBuffers = {};
  let cryptoKeys = {}; // {contactId: CryptoKey} for AES-GCM
  let ws = null;
  let wsReconnectAttempts = 0;
  const MAX_RECONNECT_ATTEMPTS = 10;
  const RECONNECT_DELAY = 1000;

  // --- Storage Functions (IndexedDB + Cache API fallback) ---
  function isIDBSupported() {
    return typeof indexedDB !== 'undefined' && indexedDB !== null;
  }

  function isCacheAPISupported() {
    return typeof caches !== 'undefined' && caches !== null;
  }

  function isWebSQLSupported() {
    return typeof openDatabase !== 'undefined' && openDatabase !== null;
  }

  async function initCacheAPI() {
    if (!isCacheAPISupported()) return false;

    try {
      cacheAPI = await caches.open(CACHE_NAME);
      return true;
    } catch (e) {
      console.warn('[Cache] Failed to initialize:', e);
      return false;
    }
  }

  function initWebSQL() {
    if (!isWebSQLSupported()) return false;

    try {
      webSQL = openDatabase(WEBSQL_DB_NAME, WEBSQL_VERSION, 'Aether Mesh Data', WEBSQL_SIZE);
      if (webSQL) {
        // Create tables
        webSQL.transaction(function(tx) {
          tx.executeSql('CREATE TABLE IF NOT EXISTS avatars (key TEXT PRIMARY KEY, data BLOB)', []);
          tx.executeSql('CREATE TABLE IF NOT EXISTS messages (id TEXT PRIMARY KEY, chat_id TEXT, data TEXT, timestamp INTEGER)', []);
        });
        return true;
      }
    } catch (e) {
      console.warn('[WebSQL] Failed to initialize:', e);
    }
    return false;
  }

  async function webSQLPut(table, key, data) {
    if (!webSQL) return false;

    return new Promise((resolve) => {
      webSQL.transaction(function(tx) {
        if (table === 'avatars') {
          // Convert Uint8Array to base64 for storage
          const base64 = btoa(String.fromCharCode(...data));
          tx.executeSql('INSERT OR REPLACE INTO avatars (key, data) VALUES (?, ?)', [key, base64], function() {
            resolve(true);
          }, function(tx, error) {
            console.warn('[WebSQL] Put failed:', error);
            resolve(false);
          });
        }
      });
    });
  }

  async function webSQLGet(table, key) {
    if (!webSQL) return null;

    return new Promise((resolve) => {
      webSQL.transaction(function(tx) {
        if (table === 'avatars') {
          tx.executeSql('SELECT data FROM avatars WHERE key = ?', [key], function(tx, results) {
            if (results.rows.length > 0) {
              try {
                const base64 = results.rows.item(0).data;
                const binaryString = atob(base64);
                const bytes = new Uint8Array(binaryString.length);
                for (let i = 0; i < binaryString.length; i++) {
                  bytes[i] = binaryString.charCodeAt(i);
                }
                resolve(bytes.buffer);
              } catch (e) {
                console.warn('[WebSQL] Decode failed:', e);
                resolve(null);
              }
            } else {
              resolve(null);
            }
          }, function(tx, error) {
            console.warn('[WebSQL] Get failed:', error);
            resolve(null);
          });
        }
      });
    });
  }

  async function cachePut(key, data, type = 'application/octet-stream') {
    if (!cacheAPI) return false;

    try {
      const response = new Response(data, {
        headers: { 'Content-Type': type }
      });
      await cacheAPI.put(`/${key}`, response);
      return true;
    } catch (e) {
      console.warn('[Cache] Put failed:', e);
      return false;
    }
  }

  async function cacheGet(key) {
    if (!cacheAPI) return null;

    try {
      const response = await cacheAPI.match(`/${key}`);
      if (response) {
        return await response.arrayBuffer();
      }
    } catch (e) {
      console.warn('[Cache] Get failed:', e);
    }
    return null;
  }

  async function initStorage() {
    // Try IndexedDB first
    if (isIDBSupported()) {
      try {
        await new Promise((resolve, reject) => {
          const req = indexedDB.open(DB_NAME, 1);
          req.onupgradeneeded = (e) => {
            const dbx = e.target.result;
            if(!dbx.objectStoreNames.contains(STORE_CHATS)) dbx.createObjectStore(STORE_CHATS, { keyPath: 'ts' });
            if(!dbx.objectStoreNames.contains(STORE_AVATARS)) dbx.createObjectStore(STORE_AVATARS, { autoIncrement: true });
          };
          req.onsuccess = (e) => { idb = e.target.result; resolve(); };
          req.onerror = (e) => reject(e);
          req.onblocked = () => reject(new Error('Blocked'));
        });
        console.log('[Storage] IndexedDB initialized successfully');
      } catch (e) {
        console.warn('[Storage] IndexedDB failed, trying Cache API:', e);
        idb = null;
      }
    } else {
      console.warn('[Storage] IndexedDB not supported, trying Cache API');
    }

    // Try Cache API as fallback
    if (!idb && isCacheAPISupported()) {
      const cacheOk = await initCacheAPI();
      if (cacheOk) {
        console.log('[Storage] Cache API initialized as fallback');
      }
    }

    // Try WebSQL as additional fallback (Safari specific)
    if (!idb && !cacheAPI && isWebSQLSupported()) {
      const webSQLOk = initWebSQL();
      if (webSQLOk) {
        console.log('[Storage] WebSQL initialized as fallback');
      }
    }

    if (!idb && !cacheAPI && !webSQL) {
      console.warn('[Storage] All storage methods failed, using localStorage only');
    }
  }

  async function idbAdd(store, obj) {
    if (!idb) return null; // Graceful fallback
    return new Promise((res, rej) => {
      try {
        const tx = idb.transaction(store, 'readwrite');
        const s = tx.objectStore(store);
        const r = s.add(obj);
        r.onsuccess = () => res(r.result);
        r.onerror = (e) => rej(e);
      } catch (e) {
        console.warn('[IDB] Add failed:', e);
        rej(e);
      }
    });
  }

  async function idbPut(store, bytes) {
    if (!idb) return null; // Graceful fallback
    return new Promise((res, rej) => {
      try {
        const tx = idb.transaction(store, 'readwrite');
        const s = tx.objectStore(store);
        const r = s.add(bytes);
        r.onsuccess = () => res(r.result);
        r.onerror = (e) => rej(e);
      } catch (e) {
        console.warn('[IDB] Put failed:', e);
        rej(e);
      }
    });
  }

  async function idbGet(store, key) {
    if (!idb) return null; // Graceful fallback
    return new Promise((res, rej) => {
      try {
        const tx = idb.transaction(store, 'readonly');
        const s = tx.objectStore(store);
        const r = s.get(key);
        r.onsuccess = () => res(r.result);
        r.onerror = (e) => rej(e);
      } catch (e) {
        console.warn('[IDB] Get failed:', e);
        rej(e);
      }
    });
  }

  async function storagePutAvatar(bytes) {
    if (idb) {
      // Use IndexedDB
      try {
        const key = await idbPut(STORE_AVATARS, bytes);
        return { type: 'idb', key };
      } catch (e) {
        console.warn('[Avatar] IndexedDB failed, trying Cache API:', e);
      }
    }

    if (cacheAPI) {
      // Use Cache API as fallback
      try {
        const cacheKey = 'avatar_' + Date.now() + '_' + Math.random();
        const success = await cachePut(cacheKey, bytes, 'image/jpeg');
        if (success) {
          return { type: 'cache', key: cacheKey };
        }
      } catch (e) {
        console.warn('[Avatar] Cache API failed:', e);
      }
    }

    // Try WebSQL as fallback
    if (webSQL) {
      try {
        const webSQLKey = 'avatar_' + Date.now() + '_' + Math.random();
        const success = await webSQLPut('avatars', webSQLKey, bytes);
        if (success) {
          return { type: 'websql', key: webSQLKey };
        }
      } catch (e) {
        console.warn('[Avatar] WebSQL failed:', e);
      }
    }

    // Final fallback: base64 in localStorage
    try {
      const base64 = btoa(String.fromCharCode(...bytes));
      if (base64.length < 1024 * 1024) { // Limit to 1MB
        return { type: 'base64', data: base64 };
      }
    } catch (e) {
      console.warn('[Avatar] Base64 fallback failed:', e);
    }

    return null;
  }

  async function storageGetAvatar(storageInfo) {
    if (!storageInfo) return null;

    try {
      if (storageInfo.type === 'idb' && idb) {
        return await idbGet(STORE_AVATARS, storageInfo.key);
      } else if (storageInfo.type === 'cache' && cacheAPI) {
        return await cacheGet(storageInfo.key);
      } else if (storageInfo.type === 'websql' && webSQL) {
        return await webSQLGet('avatars', storageInfo.key);
      } else if (storageInfo.type === 'base64' && storageInfo.data) {
        const binaryString = atob(storageInfo.data);
        const bytes = new Uint8Array(binaryString.length);
        for (let i = 0; i < binaryString.length; i++) {
          bytes[i] = binaryString.charCodeAt(i);
        }
        return bytes.buffer;
      }
    } catch (e) {
      console.warn('[Avatar] Get failed:', e);
    }

    return null;
  }

  async function storageUrlFromAvatar(storageInfo) {
    if (!storageInfo) return '';

    try {
      const buffer = await storageGetAvatar(storageInfo);
      if (buffer) {
        const blob = new Blob([buffer], { type: 'image/jpeg' });
        return URL.createObjectURL(blob);
      }
    } catch (e) {
      console.warn('[Avatar] URL creation failed:', e);
    }

    return '';
  }

  async function idbGetMessages(chatId) {
    if (!idb) return [];
    return new Promise((res, rej) => {
      const tx = idb.transaction(STORE_CHATS, 'readonly');
      const s = tx.objectStore(STORE_CHATS);
      const out = [];
      const req = s.openCursor();
      req.onsuccess = (e) => {
        const cur = e.target.result;
        if (!cur) { out.sort((a,b)=>a.ts-b.ts); res(out); return; }
        const v = cur.value;
        if (v.chatId === chatId) out.push(v);
        cur.continue();
      };
      req.onerror = (e) => rej(e);
    });
  } // ms

  function connectWebSocket() {
    try {
      console.log('[WS] Attempting to connect to ws://' + location.hostname + '/ws');
      ws = new WebSocket('ws://' + location.hostname + '/ws');
      
      ws.onopen = () => {
        console.log('[WS] Connected!');
        wsReconnectAttempts = 0;
        byId('connection-dot').classList.add('connected');
        byId('status-text').innerText = '✅ Онлайн';
        loadDB();
        renderProfile();
        fetchConfig();
        renderChatList();
        renderContacts();
        renderNetwork();
        refreshStats();
      };

      ws.onerror = (err) => {
        console.error('[WS] Error:', err);
        byId('connection-dot').classList.remove('connected');
        byId('status-text').innerText = '⚠ Ошибка подключения';
      };

      ws.onclose = () => {
        console.log('[WS] Closed, attempting reconnect...');
        byId('connection-dot').classList.remove('connected');
        byId('status-text').innerText = '❌ Отключено, переподключение...';
        
        // Try to reconnect
        if (wsReconnectAttempts < MAX_RECONNECT_ATTEMPTS) {
          wsReconnectAttempts++;
          console.log('[WS] Reconnect attempt', wsReconnectAttempts);
          setTimeout(connectWebSocket, RECONNECT_DELAY);
        } else {
          byId('status-text').innerText = '❌ Не удалось подключиться';
        }
      };

      ws.onmessage = async (e) => {
        if (typeof e.data === 'string') {
          const d = JSON.parse(e.data);
          if (d.type === 'ack' && currentTx?.msgId === d.msgId) currentTx.resolve(d.seq);
        } else {
          handlePacket(await e.data.arrayBuffer());
        }
      };
    } catch (err) {
      console.error('[WS] Connection error:', err);
      byId('status-text').innerText = '❌ Ошибка: ' + err.message;
    }
  }

  // Check browser capabilities and show appropriate warnings
  function checkBrowserCapabilities() {
    const isSafari = /^((?!chrome|android).)*safari/i.test(navigator.userAgent);
    const capabilities = {
      indexedDB: isIDBSupported(),
      cacheAPI: isCacheAPISupported(),
      webSQL: isWebSQLSupported(),
      localStorage: false
    };

    // Check localStorage
    try {
      localStorage.setItem('test', 'test');
      localStorage.removeItem('test');
      capabilities.localStorage = true;
    } catch (e) {
      console.warn('[Browser] localStorage not available');
    }

    // Determine best available storage
    let bestStorage = 'none';
    if (capabilities.indexedDB) bestStorage = 'IndexedDB';
    else if (capabilities.cacheAPI) bestStorage = 'Cache API';
    else if (capabilities.webSQL) bestStorage = 'WebSQL';
    else if (capabilities.localStorage) bestStorage = 'localStorage';

    console.log('[Browser] Capabilities:', capabilities);
    console.log('[Browser] Best storage method:', bestStorage);

    // Show appropriate warnings
    const warningEl = byId('safari-warning');
    if (warningEl) {
      if (isSafari && !capabilities.indexedDB && !capabilities.cacheAPI && !capabilities.webSQL) {
        warningEl.style.display = 'block';
        warningEl.innerText = '⚠️ Ограниченный режим (localStorage)';
        warningEl.title = 'Safari блокирует расширенное хранение. Используется localStorage с ограничениями.';
      } else if (isSafari && (!capabilities.indexedDB || !capabilities.localStorage)) {
        warningEl.style.display = 'block';
        warningEl.innerText = '⚠️ Режим совместимости';
        warningEl.title = 'Safari использует альтернативные методы хранения для совместимости.';
      } else if (!isSafari && !capabilities.indexedDB) {
        warningEl.style.display = 'block';
        warningEl.innerText = '⚠️ Ограниченное хранилище';
        warningEl.title = 'Браузер имеет ограничения на хранение данных.';
      } else {
        warningEl.style.display = 'none';
      }
    }

    return capabilities;
  }

  // --- INITIALIZATION ---
  const capabilities = checkBrowserCapabilities();
  initStorage().then(() => {
    console.log('[Init] Storage initialized successfully');
    connectWebSocket();
  }).catch((error) => {
    console.error('[Init] Failed to initialize storage:', error);
    // Try to start anyway with degraded functionality
    connectWebSocket();
  });

  // --- API helpers ---
  async function refreshStats() {
    try {
      const r = await fetch('/api/stats').then(x => x.json()).catch(() => null);
      if (!r) {
        byId('stat-tx').innerText = '-';
        byId('stat-rx').innerText = '-';
        byId('stat-crc').innerText = '-';
        byId('stat-ws').innerText = '-';
        byId('stat-node').innerText = '-';
        return;
      }
      byId('stat-tx').innerText = r.tx || 0;
      byId('stat-rx').innerText = r.rx || 0;
      byId('stat-crc').innerText = r.crc || 0;
      byId('stat-ws').innerText = r.ws || 0;
      byId('stat-node').innerText = r.node || '-';
      updateNodeDisplay();

    } catch (e) {
      console.warn('Stats fetch failed:', e);
    }
  }

  async function fetchConfig() {
    const r = await fetch('/api/config').then(x => x.json()).catch(() => null);
    if (!r) return;
    byId('cfg-freq').value = r.freq; // Freq
    byId('cfg-sf').value = r.sf;
    byId('cfg-bw').value = r.bw;
    byId('cfg-cr').value = r.cr;
    byId('cfg-pwr').value = r.pwr;
    if (byId('cfg-token')) byId('cfg-token').value = r.token || '';

    // Load profile from device (server-side storage)
    if (r.name && r.name.length > 0) {
      db.me.name = r.name;
      // Try to load avatar from device if available
      if (r.avatar && r.avatar.length > 0) {
        try {
          // Decode base64 avatar from server
          const binaryString = atob(r.avatar);
          const bytes = new Uint8Array(binaryString.length);
          for (let i = 0; i < binaryString.length; i++) {
            bytes[i] = binaryString.charCodeAt(i);
          }
          // Store locally using best available method
          const storageInfo = await storagePutAvatar(bytes);
          if (storageInfo) {
            db.me.avatarStorage = storageInfo;
          }
        } catch (e) {
          console.warn('[Profile] Failed to decode server avatar:', e);
        }
      }
      saveDB();
      await renderProfile();
      updateNodeDisplay();
    }
  }

  async function saveProfileToServer(name, avatarBytes = null) {
    try {
      const formData = new FormData();
      formData.append('name', name);
      if (avatarBytes) {
        const avatarBlob = new Blob([avatarBytes], { type: 'image/jpeg' });
        formData.append('avatar', avatarBlob, 'avatar.jpg');
      }

      const headers = {};
      if (byId('cfg-token') && byId('cfg-token').value) {
        headers['X-API-Token'] = byId('cfg-token').value;
      }

      const response = await fetch('/api/profile', {
        method: 'POST',
        headers,
        body: formData
      });

      return response.ok;
    } catch (e) {
      console.warn('[Server] Profile save failed:', e);
      return false;
    }
  }
  async function applyConfig() {
    const freq = parseFloat(byId('cfg-freq').value);
    const sf = parseInt(byId('cfg-sf').value);
    const bw = parseFloat(byId('cfg-bw').value);
    const cr = parseInt(byId('cfg-cr').value);
    const pwr = parseInt(byId('cfg-pwr').value);

    // Validation
    if (freq < 410 || freq > 915) { showConfigStatus('❌ Freq должна быть 410-915 MHz', 'error'); return; }
    if (sf < 6 || sf > 12) { showConfigStatus('❌ SF должен быть 6-12', 'error'); return; }
    if (bw <= 0) { showConfigStatus('❌ BW должна быть > 0', 'error'); return; }
    if (cr < 5 || cr > 8) { showConfigStatus('❌ CR должен быть 5-8', 'error'); return; }
    if (pwr < 2 || pwr > 22) { showConfigStatus('❌ Power должна быть 2-22 dBm', 'error'); return; }

    const body = { freq, sf, bw, cr, pwr };
    if (byId('cfg-token') && byId('cfg-token').value) body.token = byId('cfg-token').value;

    showConfigStatus('⏳ Применение параметров...', 'info');
    try {
      const res = await fetch('/api/config', {
        method: 'POST',
        headers: {'Content-Type':'application/json'},
        body: JSON.stringify(body)
      });
      if (res.ok) {
        showConfigStatus('✅ Параметры применены', 'success');
        setTimeout(fetchConfig, 500);
      } else if (res.status === 401) {
        showConfigStatus('❌ Неверный токен', 'error');
      } else {
        showConfigStatus('❌ Ошибка сервера', 'error');
      }
    } catch (e) {
      showConfigStatus('❌ Ошибка сети: ' + e.message, 'error');
    }
  }

  function showConfigStatus(msg, type) {
    const el = byId('config-status');
    if (!el) return;
    el.textContent = msg;
    el.style.display = 'block';
    el.style.background = type === 'success' ? 'rgba(76, 175, 80, 0.2)' : type === 'error' ? 'rgba(255, 68, 68, 0.2)' : 'rgba(255, 165, 0, 0.2)';
    el.style.color = type === 'success' ? '#4caf50' : type === 'error' ? '#ff4444' : '#ffa500';
    if (type === 'success') setTimeout(() => { el.style.display = 'none'; }, 2000);
  }

  // --- PACKET HANDLING ---
  async function handlePacket(buffer) {
    const view = new DataView(buffer);
    const rssi = view.getUint8(0) - 150;
    const snr = new Int8Array(buffer.slice(1,2))[0];
    const packet = buffer.slice(2);
    const pktView = new DataView(packet);

    if (packet.byteLength < 8) return;

    const type = pktView.getUint8(0);
    const senderId = pktView.getUint32(1).toString(16).toUpperCase().padStart(8,'0');

    // HEARTBEAT
    if (type === TYPE.HEARTBEAT) {
      const battery = pktView.getUint8(5);
      const fw = pktView.getUint8(6);
      updateNetworkStatus(senderId, rssi, snr);
      return;
    }

    updateNetworkStatus(senderId, rssi, snr);

    const msgId = pktView.getUint8(5);
    const seq = pktView.getUint8(6);
    const total = pktView.getUint8(7);

    if (total === 0 || total > 50 || seq >= total) return;

    const payload = packet.slice(8);
    const key = `${senderId}-${msgId}`;
    if (!rxBuffers[key]) rxBuffers[key] = { chunks: new Array(total), count: 0, total };

    if (!rxBuffers[key].chunks[seq]) {
      rxBuffers[key].chunks[seq] = payload;
      rxBuffers[key].count++;
    }

    if (rxBuffers[key].count === total) {
      const fullData = joinChunks(rxBuffers[key].chunks);
      delete rxBuffers[key];
      processCompleteMessage(type, senderId, fullData);
    }
  }

  async function processCompleteMessage(type, senderId, data) {
    if (type === TYPE.PROFILE) {
      const nameLen = data[0];
      const name = new TextDecoder().decode(data.slice(1, 1+nameLen));
      const av = data.slice(1+nameLen);
      let avatarStorage = null;
      if (av && av.length) {
        avatarStorage = await storagePutAvatar(av);
      }
      db.network[senderId] = { ...db.network[senderId], name, avatarStorage };
      if (db.contacts[senderId]) {
        db.contacts[senderId].avatarStorage = avatarStorage;
        saveDB();
        await renderContacts();
      }
      await renderNetwork();
    }
    else if (type === TYPE.DATA || type === TYPE.DATA_ENC) {
      let bytes = data;
      if (type === TYPE.DATA_ENC && cryptoKeys[senderId]) {
        try {
          const dec = await decryptAES(bytes, cryptoKeys[senderId]);
          bytes = dec;
        } catch (e) { console.warn('Decrypt failed', e); }
      }
      await saveMessageIndexed(senderId, senderId, bytes, false);
    }
    else if (type === TYPE.GROUP_MSG) {
      const dv = new DataView(data.buffer);
      const groupId = dv.getUint32(0).toString(16).toUpperCase().padStart(8,'0');
      const content = data.slice(4);
      if (db.groups[groupId]) {
        await saveMessageIndexed(groupId, senderId, content, false);
      }
    }
    else if (type === TYPE.GROUP_INVITE) {
      const dv = new DataView(data.buffer);
      const gId = dv.getUint32(0).toString(16).toUpperCase().padStart(8,'0');
      const nLen = data[4];
      const gName = new TextDecoder().decode(data.slice(5, 5+nLen));
      if(!db.groups[gId]) {
        if(confirm(`Приглашение в группу "${gName}" от ${getDisplayName(senderId)}. Вступить?`)) {
          db.groups[gId] = { name: gName, members: [] };
          saveDB();
          renderChatList();
        }
      }
    }
  }


// --- MESSAGING ---
byId('send-btn').onclick = sendMessage;

async function sendMessage() {
  const input = byId('msg-input');
  const text = input.value.trim();
  if(!text) return;
  const chatId = activeChatId;
  const isGroup = !!db.groups[chatId];

  let data = new TextEncoder().encode(renderMarkdown(text));
  input.value = '';
  await saveMessageIndexed(chatId, 'ME', data, true);

  if (isGroup) {
    const gIdVal = parseInt(chatId, 16);
    const gIdBytes = new Uint8Array(4);
    new DataView(gIdBytes.buffer).setUint32(0, gIdVal);
    const payload = new Uint8Array(4 + data.length);
    payload.set(gIdBytes); payload.set(data, 4);

    const redundancy = 2;
    for (let k = 0; k < redundancy; k++) {
      await sendPacket(payload, TYPE.GROUP_MSG, null, false, k, redundancy);
    }
  } else {
    const key = cryptoKeys[chatId];
    let payload = data;
    let type = TYPE.DATA;
    if (key) {
      payload = await encryptAES(data, key);
      type = TYPE.DATA_ENC;
    }
    await sendPacket(payload, type, chatId, true, 0, 1);
  }
}

// --- Encryption placeholders ---
// These are minimal implementations: if a CryptoKey exists in `cryptoKeys[id]`,
// they will attempt to use SubtleCrypto AES-GCM. Otherwise they return the data unchanged.
async function encryptAES(data, key) {
  if (!key) return data;
  try {
    // assume `key` is a CryptoKey
    const iv = crypto.getRandomValues(new Uint8Array(12));
    const ct = new Uint8Array(await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, key, data));
    const out = new Uint8Array(12 + ct.length);
    out.set(iv, 0); out.set(ct, 12);
    return out;
  } catch (e) {
    console.warn('encryptAES failed, fallback to plaintext', e);
    return data;
  }
}

async function decryptAES(data, key) {
  if (!key) return data;
  try {
    const iv = data.slice(0, 12);
    const ct = data.slice(12);
    const res = new Uint8Array(await crypto.subtle.decrypt({ name: 'AES-GCM', iv }, key, ct));
    return res;
  } catch (e) {
    console.warn('decryptAES failed, returning original', e);
    return data;
  }
}

// Low level sender with exponential backoff and redundancy awareness
async function sendPacket(data, type, destHexId, waitAck, redundancyIndex = 0, redundancyCount = 1) {
  const msgId = Math.floor(Math.random()*255);
  const total = Math.ceil(data.length/CHUNK_SIZE);
  if (total === 0) return;

  for(let i=0; i<total; i++) {
    const chunk = data.slice(i*CHUNK_SIZE, (i+1)*CHUNK_SIZE);
    const header = new Uint8Array(8);
    header[0] = type;
    if(destHexId) {
      const dVal = parseInt(destHexId, 16);
      new DataView(header.buffer).setUint32(1, dVal);
    }
    header[5] = msgId; header[6] = i; header[7] = total;

    const pkt = new Uint8Array(header.length + chunk.length);
    pkt.set(header); pkt.set(chunk, 8);

    let sent = false;
    let attempts = 0;
    while(!sent && attempts < 4) {
      if(ws.readyState===1) ws.send(pkt);
      if(waitAck) {
        const ok = await new Promise(r => {
          currentTx = { msgId, resolve: (s)=>{ if(s===i) r(true); } };
          const timeouts = [2000, 3000, 5000, 8000];
          setTimeout(()=>r(false), timeouts[Math.min(attempts, timeouts.length-1)]);
        });
        if(ok) sent = true; else {
          attempts++;
          await sleep(200 + Math.pow(2, attempts) * 150 + Math.random()*200);
        }
      } else {
        sent = true;
        await sleep(150 + Math.random()*300 + redundancyIndex*200);
      }
    }
  }
}

// --- UI & NAVIGATION ---
function openChat(id) {
  activeChatId = id;
  switchView('view-conversation');
  const isGroup = !!db.groups[id];
  const name = isGroup ? db.groups[id].name : getDisplayName(id);
  byId('header-title').innerText = name;
  byId('back-btn').style.display = 'block';
  byId('main-nav').style.display = 'none';
  renderMessages(id);
}
byId('back-btn').onclick = () => {
  activeChatId = null;
  switchView('view-chats');
  byId('header-title').innerText = 'Aether Mesh';
  byId('back-btn').style.display = 'none';
  byId('main-nav').style.display = 'flex';
};

async function renderMessages(chatId) {
  const cont = byId('messages-container');
  cont.innerHTML = '';
  const hist = await idbGetMessages(chatId);
  hist.forEach(m => {
    const div = document.createElement('div');
    const isMe = m.sender === 'ME';
    div.className = `msg ${isMe ? 'out' : 'in'}`;

    let content = m.isImg ? `<img src="${m.text}">` : m.text;
    let senderName = isMe ? '' : `<div class="sender">${getDisplayName(m.sender)}</div>`;
    div.innerHTML = `${senderName}${content}<div class="meta">${new Date(m.ts).toLocaleTimeString([],{hour:'2-digit',minute:'2-digit'})}</div>`;
    cont.appendChild(div);
  });
  cont.scrollTop = cont.scrollHeight;
}

async function saveMessageIndexed(chatId, senderId, data, isMe) {
  const isImg = (data.length > 2 && data[0]===0xFF && data[1]===0xD8);
  let text = '';
  if(isImg) {
    text = URL.createObjectURL(new Blob([data]));
  } else {
    text = new TextDecoder().decode(data);
  }
  const msg = {
    chatId, sender: isMe ? 'ME' : senderId, text, isImg, ts: Date.now()
  };
  await idbAdd(STORE_CHATS, msg);
  if(!db.chats[chatId]) db.chats[chatId] = { count: 0 };
  db.chats[chatId].count++;
  saveDB();
  if(activeChatId === chatId) renderMessages(chatId);
  renderChatList();
}

// --- GROUPS & CONTACTS ---
byId('fab-create-group').onclick = () => {
  const list = byId('group-candidates-list');
  list.innerHTML = '';
  Object.keys(db.contacts).forEach(id => {
    list.innerHTML += `
      <div class="contact-select-row">
        <input type="checkbox" value="${id}">
        <span>${db.contacts[id].name}</span>
      </div>`;
  });
  byId('modal-group').classList.remove('hidden');
};

  byId('confirm-create-group').onclick = async () => {
    const name = byId('new-group-name').value.trim();
    const checks = document.querySelectorAll('#group-candidates-list input:checked');
    if(!name || name.length === 0) return alert('⚠️ Введите название группы');
    if(checks.length === 0) return alert('⚠️ Выберите хотя бы одного участника');
    
    const gid = Math.floor(Math.random() * 0xFFFFFFFF).toString(16).toUpperCase().padStart(8,'0');
    db.groups[gid] = { name: name, members: [] };
    saveDB();

    const nameBytes = new TextEncoder().encode(name);
    const payload = new Uint8Array(4 + 1 + nameBytes.length);
    new DataView(payload.buffer).setUint32(0, parseInt(gid, 16));
    payload[4] = nameBytes.length;
    payload.set(nameBytes, 5);

    for(let chk of checks) {
      await sendPacket(payload, TYPE.GROUP_INVITE, chk.value, true);
    }

    byId('new-group-name').value = '';
    closeModal('modal-group');
    renderChatList();
    alert('✅ Группа создана и приглашения отправлены');
  };
  function addToContacts(id, name) {
    const avatarStorage = db.network[id]?.avatarStorage || null;
    db.contacts[id] = { name: name || 'User', avatarStorage };
    saveDB();
    renderContacts();
    alert('Контакт добавлен: ' + name);
  }
// --- RENDERING LISTS ---
  function renderChatList() {
    const list = byId('chat-list');
    const items = [];
    
    // Add groups
    Object.keys(db.groups).forEach(id => {
      const count = db.chats[id]?.count || 0;
      items.push({ type: 'group', id, name: db.groups[id].name, count, net: db.network[id] });
    });
    
    // Add 1-on-1 chats
    Object.keys(db.chats).forEach(id => {
      if (!db.groups[id]) {
        const count = db.chats[id]?.count || 0;
        const dispName = getDisplayName(id);
        const net = db.network[id];
        items.push({ type: 'contact', id, name: dispName, count, net });
      }
    });

    if (items.length === 0) {
      list.innerHTML = '<div class="empty-placeholder">Нет активных чатов</div>';
      return;
    }

    list.innerHTML = items.map(it => {
      const net = it.net;
      const badges = net ? `<span class="badge">RSSI ${net.rssi}</span>` : '';
      const icon = it.type === 'group' ? '📢' : '💬';
      return `<div class="list-item" onclick="openChat('${it.id}')">
        <div class="avatar">${icon}</div>
        <div class="item-info">
          <div class="item-title">${it.name}</div>
          <div class="item-sub"><span>${it.count} сообщений</span>${badges}</div>
        </div>
      </div>`;
    }).join('');
  }
  async function renderNetwork() {
    const list = byId('network-list');
    if (Object.keys(db.network).length === 0) {
      list.innerHTML = '<div class="empty-placeholder">Никаких устройств не обнаружено</div>';
      return;
    }
    list.innerHTML = '';
    for (const id of Object.keys(db.network)) {
      const u = db.network[id];
      const isContact = !!db.contacts[id];
      let avatarUrl = '';
      if (u.avatarStorage) avatarUrl = await storageUrlFromAvatar(u.avatarStorage);
      const rssiBar = (u.rssi || 0) > -70 ? '█' : '▄';
      list.innerHTML += `
        <div class="list-item">
          <div class="avatar">${avatarUrl?`<img src="${avatarUrl}">`:u.name?u.name.charAt(0).toUpperCase():'🤖'}</div>
          <div class="item-info">
            <div class="item-title">${u.name || 'Unknown'}</div>
            <div class="item-sub">
              <span class="badge">RSSI: ${u.rssi ?? '-'} dBm ${rssiBar}</span>
              <span class="badge">SNR: ${u.snr ?? '-'}</span>
            </div>
          </div>
          ${!isContact ? `<button class="item-action" onclick="addToContacts('${id}','${(u.name || 'User').replace(/'/g, "\\'")}')">➕</button>` : ''}
        </div>`;
    }
  }
  async function renderContacts() {
    const list = byId('contacts-list');
    if (Object.keys(db.contacts).length === 0) {
      list.innerHTML = '<div class="empty-placeholder">Контактов нет</div>';
      return;
    }
    list.innerHTML = '';
    for (const id of Object.keys(db.contacts)) {
      const u = db.contacts[id];
      let avatarUrl = '';
      if (u.avatarStorage) avatarUrl = await storageUrlFromAvatar(u.avatarStorage);
      const isOnline = !!db.network[id];
      const onlineIndicator = isOnline ? '🟢' : '⚫';
      list.innerHTML += `<div class="list-item" onclick="openChat('${id}')">
        <div class="avatar">${avatarUrl?`<img src="${avatarUrl}">`:u.name?u.name.charAt(0).toUpperCase():'👤'}</div>
        <div class="item-info">
          <div class="item-title">${u.name} ${onlineIndicator}</div>
        </div>
      </div>`;
    }
  }
// --- UTILS ---
function switchView(vid) {
  document.querySelectorAll('.view').forEach(v=>v.classList.remove('active'));
  document.querySelectorAll('.tab-btn').forEach(b=>b.classList.remove('active'));
  byId(vid).classList.add('active');
  const btn = document.querySelector(`.tab-btn[data-target="${vid}"]`);
  if(btn) btn.classList.add('active');
}

function getDisplayName(id) {
  if(id === 'ME') return 'Вы';
  return db.contacts[id]?.name || db.network[id]?.name || `ID:${id.substr(0,4)}`;
}
function saveDB() {
  try {
    localStorage.setItem('aether_db_v32', JSON.stringify({
      me: db.me,
      contacts: db.contacts,
      groups: db.groups,
      chats: db.chats
    }));
  } catch (e) {
    console.warn('[Storage] localStorage save failed (Safari private mode?):', e);
    // Continue without saving - data will be lost on refresh but app keeps working
  }
}

function loadDB() {
  try {
    const raw = localStorage.getItem('aether_db_v32');
    if(raw) {
      const d = JSON.parse(raw);
      db.me = d.me || db.me;
      db.contacts = d.contacts || {};
      db.groups = d.groups || {};
      db.chats = d.chats || {};
    }
  } catch (e) {
    console.warn('[Storage] localStorage load failed (Safari private mode?):', e);
    // Continue with default values
  }
}

function updateNetworkStatus(id, rssi, snr) {
  if(!db.network[id]) db.network[id] = {rssi:0, snr:0};
  db.network[id].rssi = rssi;
  db.network[id].snr = snr;

  // Update last RSSI for header indicator
  window.lastRSSI = rssi;

  renderNetwork();
  updateHeaderIndicators();
}

async function renderProfile() {
  byId('my-name').value = db.me.name || 'User';
  const avatarEl = byId('my-avatar');
  if (avatarEl) {
    // Clear previous avatar
    avatarEl.style.backgroundImage = '';

    if (db.me.avatarStorage) {
      const avatarUrl = await storageUrlFromAvatar(db.me.avatarStorage);
      if (avatarUrl) {
        avatarEl.style.backgroundImage = `url(${avatarUrl})`;
      }
    }
  }
  updateNodeDisplay();
}

function updateNodeDisplay() {
  const displayName = db.me.name || (db.network[Object.keys(db.network)[0]]?.name);
  if (displayName && displayName !== 'User') {
    byId('stat-node').innerText = displayName;
  }
  }

// Markdown: **bold** and *italic*
// helper functions are defined at top for both Node and browser  // File input / attach / avatar handling
  let fileInputMode = null; // 'attach' or 'avatar' or null
  const fileInputEl = byId('file-input');
  const attachBtn = byId('attach-btn');
  const avatarBtn = byId('my-avatar');

  if (attachBtn) attachBtn.onclick = () => { fileInputMode = 'attach'; fileInputEl.click(); };
  if (avatarBtn) avatarBtn.onclick = () => { fileInputMode = 'avatar'; fileInputEl.click(); };

  if (fileInputEl) fileInputEl.onchange = async (e) => {
    const f = fileInputEl.files[0];
    if (!f) return;
    const ab = await f.arrayBuffer();
    const bytes = new Uint8Array(ab);
    if (fileInputMode === 'attach') {
      // send as message to active chat
      if (!activeChatId) return alert('Откройте чат для отправки файла');
      await saveMessageIndexed(activeChatId, 'ME', bytes, true);
      await sendPacket(bytes, TYPE.DATA, activeChatId, true);
    } else if (fileInputMode === 'avatar') {
      // save avatar using best available storage
      try {
        const storageInfo = await storagePutAvatar(bytes);
        if (storageInfo) {
          db.me.avatarStorage = storageInfo;
          saveDB();
          await renderProfile();
          alert('Аватар сохранен');
        } else {
          alert('Ошибка сохранения аватара: все методы хранения недоступны');
        }
      } catch (e) {
        console.warn('[Avatar] Save failed:', e);
        alert('Ошибка сохранения аватара (возможно, недостаточно места или режим приватности)');
      }
    }
    fileInputEl.value = '';
    fileInputMode = null;
  };

  // Save profile: persist local profile and broadcast PROFILE packet
  if (byId('save-profile')) byId('save-profile').onclick = async () => {
    const statusEl = byId('profile-status');
    const name = byId('my-name').value || db.me.name || 'User';
    
    // Show processing status
    statusEl.style.display = 'block';
    statusEl.style.backgroundColor = '#f0ad4e';
    statusEl.style.color = '#fff';
    statusEl.innerText = '⏳ Сохранение...';
    
    db.me.name = name;
    saveDB();
    await renderProfile();

    // Try to save to server for persistence across devices/browsers
    let avatarBytesForServer = null;
    if (db.me.avatarStorage) {
      try {
        const buffer = await storageGetAvatar(db.me.avatarStorage);
        if (buffer) {
          avatarBytesForServer = new Uint8Array(buffer);
        }
      } catch (e) {
        console.warn('[Profile] Failed to prepare avatar for server:', e);
      }
    }

    const serverSaved = await saveProfileToServer(name, avatarBytesForServer);
    if (!serverSaved) {
      console.warn('[Profile] Server save failed, profile saved locally only');
    }

    // build profile payload: [nameLen][name...][avatarBytes...]
    let avatarBytes = new Uint8Array(0);
    if (db.me.avatarStorage) {
      try {
        const buffer = await storageGetAvatar(db.me.avatarStorage);
        if (buffer) {
          avatarBytes = new Uint8Array(buffer);
        }
      } catch (e) {
        console.warn('[Profile] Failed to load avatar for broadcast:', e);
      }
    }
    const nameBytes = new TextEncoder().encode(name);
    const payload = new Uint8Array(1 + nameBytes.length + avatarBytes.length);
    payload[0] = nameBytes.length;
    payload.set(nameBytes, 1);
    if (avatarBytes.length) payload.set(avatarBytes, 1 + nameBytes.length);
    
    // broadcast profile (no specific dest)
    await sendPacket(payload, TYPE.PROFILE, null, false);
    updateNodeDisplay();
    
    // send profile name to device so it can update Wi-Fi SSID
    let success = false;
    try {
      const headers = {};
      if (byId('cfg-token') && byId('cfg-token').value) headers['X-API-Token'] = byId('cfg-token').value;
      
      // Try sending as URL parameter first (most compatible with Safari)
      const url = new URL('/api/profile', window.location.origin);
      url.searchParams.append('name', name);
      
      console.log('[Profile] Sending to /api/profile with param name:', name);
      console.log('[Profile] URL:', url.toString());
      
      const resp = await fetch(url.toString(), { 
        method: 'POST', 
        headers,
        cache: 'no-cache',
        credentials: 'omit'
      });
      
      console.log('[Profile] Response status:', resp.status, 'ok:', resp.ok);
      const respText = await resp.text();
      console.log('[Profile] Response body:', respText);
      
      if (resp.ok) {
        success = true;
        statusEl.style.backgroundColor = '#5cb85c';
        statusEl.style.color = '#fff';
        statusEl.innerText = `✅ Профиль сохранён!\n📡 Wi-Fi SSID: Aether-${name}`;
      } else {
        statusEl.style.backgroundColor = '#d9534f';
        statusEl.style.color = '#fff';
        statusEl.innerText = `⚠️ Ошибка обновления SSID (${resp.status})`;
        console.warn('Profile update to device failed', resp.status);
      }
    } catch (e) {
      statusEl.style.backgroundColor = '#d9534f';
      statusEl.style.color = '#fff';
      statusEl.innerText = '⚠️ Ошибка подключения к устройству';
      console.warn('Profile POST failed', e);
    }
    
    // Auto-hide status after 4 seconds
    setTimeout(() => {
      statusEl.style.display = 'none';
    }, 4000);
  };

  // Scan button: simply request a stats refresh and send heartbeat to provoke responses
  if (byId('scan-btn')) byId('scan-btn').onclick = async () => {
    refreshStats();
    if (ws.readyState === 1) ws.send(new Uint8Array([TYPE.HEARTBEAT]));
  };

// Header actions
if (byId('refresh-btn')) {
  byId('refresh-btn').onclick = async () => {
    showNotification('🔄 Обновление данных...', 'info');

    try {
      // Refresh stats
      await refreshStats();

      // Refresh system info if system tab is active
      const systemTab = byId('tab-system');
      if (systemTab && systemTab.classList.contains('active')) {
        await refreshSystemInfo();
      }

      showNotification('✅ Данные обновлены', 'success');
    } catch (e) {
      console.error('Refresh error:', e);
      showNotification('❌ Ошибка обновления', 'error');
    }
  };
}

// --- Settings actions ---
byId('apply-config').onclick = applyConfig;
byId('refresh-stats').onclick = refreshStats;
byId('send-heartbeat').onclick = () => {
  const pkt = new Uint8Array([TYPE.HEARTBEAT]);
  if (ws.readyState===1) ws.send(pkt);
};

// --- System actions ---
byId('clear-data').onclick = async () => {
  if (!confirm('⚠️ Вы уверены? Это удалит все настройки устройства и перезагрузит его!')) return;

  try {
    showNotification('🗑️ Очистка данных устройства...', 'info');

    // Clear logs first
    try {
      await fetch('/api/logs/clear', { method: 'POST' });
    } catch (e) {
      console.log('Logs clear error (non-critical):', e);
    }

    const response = await fetch('/api/clear', { method: 'POST' });
    if (response.ok) {
      const data = await response.json();
      showNotification('✅ Команда очистки отправлена, устройство перезагружается...', 'success');

      // Clear local browser data as well
      try {
        if (idb) {
          const txChats = idb.transaction(STORE_CHATS, 'readwrite');
          txChats.objectStore(STORE_CHATS).clear();
          const txAvatars = idb.transaction(STORE_AVATARS, 'readwrite');
          txAvatars.objectStore(STORE_AVATARS).clear();
        }
        if (cacheAPI) {
          await caches.delete(CACHE_NAME);
        }
        if (webSQL) {
          webSQL.transaction(tx => {
            tx.executeSql('DELETE FROM avatars');
          });
        }
        db.chats = {};
        db.contacts = {};
        db.groups = {};
        db.me = { name: 'User', avatarStorage: null };
        renderChatList();
        renderContacts();
      } catch (e) {
        console.log('Local data clear error (non-critical):', e);
      }

      // Disconnect WebSocket
      if (ws && ws.readyState === 1) {
        ws.close();
      }
    } else {
      showNotification('❌ Ошибка очистки данных', 'error');
    }
  } catch (e) {
    console.error('Clear data error:', e);
    showNotification('❌ Ошибка соединения', 'error');
  }
};

byId('restart-device').onclick = async () => {
  if (!confirm('🔄 Перезагрузить устройство?')) return;

  try {
    showNotification('🔄 Перезагрузка устройства...', 'info');
    const response = await fetch('/api/restart', { method: 'POST' });

    if (response.ok) {
      showNotification('✅ Команда перезагрузки отправлена', 'success');
      // Disconnect WebSocket
      if (ws && ws.readyState === 1) {
        ws.close();
      }
    } else {
      showNotification('❌ Ошибка перезагрузки', 'error');
    }
  } catch (e) {
    console.error('Restart error:', e);
    showNotification('❌ Ошибка соединения', 'error');
  }
};

// System info refresh
async function refreshSystemInfo() {
  try {
    const response = await fetch('/api/system');
    if (response.ok) {
      const data = await response.json();
      byId('system-heap').textContent = `${data.freeHeap}KB / ${data.totalHeap}KB`;
      byId('system-uptime').textContent = formatUptime(data.uptime);
      byId('system-temp').textContent = `${data.temperature}°C`;
    }
  } catch (e) {
    console.error('System info error:', e);
  }
}

function formatUptime(seconds) {
  const hours = Math.floor(seconds / 3600);
  const minutes = Math.floor((seconds % 3600) / 60);
  if (hours > 0) {
    return `${hours}ч ${minutes}м`;
  }
  return `${minutes}м`;
}

// Header indicators update
async function updateHeaderIndicators() {
  try {
    // Get system info for temperature and battery
    const systemResponse = await fetch('/api/system');
    if (systemResponse.ok) {
      const systemData = await systemResponse.json();
      byId('temperature').querySelector('.indicator-value').textContent = `${systemData.temperature}°C`;

    // Update battery status (show only if available)
    const batteryElement = byId('battery-status');
    const batteryValueElement = batteryElement.querySelector('.indicator-value');

    if (systemData.battery !== null && systemData.battery > 0) {
      batteryValueElement.textContent = `${systemData.battery.toFixed(2)}V`;
      batteryElement.style.display = 'flex';
    } else {
      batteryElement.style.display = 'none';
    }
    }

    // Get stats for WiFi clients
    const statsResponse = await fetch('/api/stats');
    if (statsResponse.ok) {
      const statsData = await statsResponse.json();
      byId('wifi-clients').querySelector('.indicator-value').textContent = statsData.ws || 0;
    }

    // Get LoRa signal strength (RSSI) - updated via WebSocket
    const loraSignalElement = byId('lora-signal').querySelector('.indicator-value');
    if (window.lastRSSI !== undefined) {
      loraSignalElement.textContent = `-${Math.abs(window.lastRSSI)}`;
    } else {
      loraSignalElement.textContent = '--';
    }

  } catch (e) {
    console.error('Header indicators update error:', e);
  }
}

// Interface settings
const INTERFACE_SETTINGS_KEY = 'aethermesh_interface_settings';

function loadInterfaceSettings() {
  try {
    const settings = JSON.parse(localStorage.getItem(INTERFACE_SETTINGS_KEY)) || {
      showLoraSignal: true,
      showWifiClients: true,
      showBattery: true,
      showTemperature: true
    };

    byId('show-lora-signal').checked = settings.showLoraSignal;
    byId('show-wifi-clients').checked = settings.showWifiClients;
    byId('show-battery').checked = settings.showBattery;
    byId('show-temperature').checked = settings.showTemperature;

    applyInterfaceSettings(settings);
    return settings;
  } catch (e) {
    console.error('Load interface settings error:', e);
    return null;
  }
}

function saveInterfaceSettings() {
  try {
    const settings = {
      showLoraSignal: byId('show-lora-signal').checked,
      showWifiClients: byId('show-wifi-clients').checked,
      showBattery: byId('show-battery').checked,
      showTemperature: byId('show-temperature').checked
    };

    localStorage.setItem(INTERFACE_SETTINGS_KEY, JSON.stringify(settings));
    applyInterfaceSettings(settings);

    showSettingsStatus('interface-status', 'Настройки сохранены', 'success');
    return true;
  } catch (e) {
    console.error('Save interface settings error:', e);
    showSettingsStatus('interface-status', 'Ошибка сохранения', 'error');
    return false;
  }
}

function applyInterfaceSettings(settings) {
  const indicators = {
    'lora-signal': settings.showLoraSignal,
    'wifi-clients': settings.showWifiClients,
    'battery-status': settings.showBattery,
    'temperature': settings.showTemperature
  };

  Object.entries(indicators).forEach(([id, show]) => {
    const element = byId(id);
    if (element) {
      element.style.display = show ? 'flex' : 'none';
    }
  });
}

function resetInterfaceSettings() {
  localStorage.removeItem(INTERFACE_SETTINGS_KEY);

  // Reset checkboxes
  byId('show-lora-signal').checked = true;
  byId('show-wifi-clients').checked = true;
  byId('show-battery').checked = true;
  byId('show-temperature').checked = true;

  // Apply default settings
  applyInterfaceSettings({
    showLoraSignal: true,
    showWifiClients: true,
    showBattery: true,
    showTemperature: true
  });

  showSettingsStatus('interface-status', 'Настройки сброшены', 'info');
}

// Event listeners for interface settings
byId('save-interface-settings').onclick = saveInterfaceSettings;
byId('reset-interface-settings').onclick = resetInterfaceSettings;

// Auto refresh header indicators every 5 seconds
setInterval(updateHeaderIndicators, 5000);

// Initial updates
updateHeaderIndicators();
loadInterfaceSettings();


// Initialize system tab observer for system info updates
let systemTabObserver = new MutationObserver((mutations) => {
  mutations.forEach((mutation) => {
    if (mutation.type === 'attributes' && mutation.attributeName === 'class') {
      const target = mutation.target;
      if (target.id === 'tab-system' && target.classList.contains('active')) {
        refreshSystemInfo();
      }
    }
  });
});

if (byId('tab-system')) {
  systemTabObserver.observe(byId('tab-system'), { attributes: true });
}


  // OTA upload
  if (byId('ota-upload')) byId('ota-upload').onclick = async () => {
    const f = byId('ota-file').files[0];
    if(!f) return showOtaStatus('❌ Выберите файл прошивки (.bin)', 'error');
    if (f.size > 3000000) return showOtaStatus('❌ Файл слишком большой (макс 3 МБ)', 'error');

    showOtaStatus('⏳ Загрузка прошивки...', 'info');
    const fd = new FormData(); fd.append('update', f);
    const headers = {};
    if (byId('cfg-token') && byId('cfg-token').value) headers['X-API-Token'] = byId('cfg-token').value;

    try {
      const r = await fetch('/update', { method: 'POST', headers, body: fd });
      if (r.ok) {
        showOtaStatus('✅ Прошивка загружена. Устройство перезагружается...', 'success');
        byId('ota-file').value = '';
      } else if (r.status === 401) {
        showOtaStatus('❌ Неверный токен', 'error');
      } else {
        showOtaStatus('❌ Ошибка загрузки', 'error');
      }
    } catch(e) {
      showOtaStatus('❌ Ошибка сети: ' + e.message, 'error');
    }
  };

  function showSettingsStatus(elementId, msg, type) {
    const el = byId(elementId);
    if (!el) return;
    el.textContent = msg;
    el.style.display = 'block';
    el.style.background = type === 'success' ? 'rgba(76, 175, 80, 0.2)' : type === 'error' ? 'rgba(255, 68, 68, 0.2)' : 'rgba(255, 165, 0, 0.2)';
    el.style.color = type === 'success' ? '#4caf50' : type === 'error' ? '#ff4444' : '#ffa500';
    setTimeout(() => { el.style.display = 'none'; }, 3000);
  }

  // Modern notification system
  function showNotification(message, type = 'info', duration = 3000) {
    const notification = document.createElement('div');
    notification.className = `notification ${type}`;
    notification.innerHTML = `
      <div class="notification-header">
        <span class="notification-title">${type === 'success' ? '✅' : type === 'error' ? '❌' : type === 'warning' ? '⚠️' : 'ℹ️'}</span>
      </div>
      <div class="notification-message">${message}</div>
      <button class="notification-close">&times;</button>
    `;

    document.body.appendChild(notification);

    // Show with animation
    setTimeout(() => notification.classList.add('show'), 10);

    // Auto hide
    const hideTimeout = setTimeout(() => hideNotification(notification), duration);

    // Close button
    notification.querySelector('.notification-close').onclick = () => {
      clearTimeout(hideTimeout);
      hideNotification(notification);
    };

    function hideNotification(el) {
      el.classList.remove('show');
      setTimeout(() => el.remove(), 300);
    }
  }

  function showOtaStatus(msg, type) {
    const el = byId('ota-status');
    if (!el) return;
    el.textContent = msg;
    el.style.display = 'block';
    el.style.background = type === 'success' ? 'rgba(76, 175, 80, 0.2)' : type === 'error' ? 'rgba(255, 68, 68, 0.2)' : 'rgba(255, 165, 0, 0.2)';
    el.style.color = type === 'success' ? '#4caf50' : type === 'error' ? '#ff4444' : '#ffa500';
    if (type === 'success') setTimeout(() => { el.style.display = 'none'; }, 3000);
  }
// Tabs
document.querySelectorAll('.tab-btn').forEach(b => b.onclick = () => switchView(b.dataset.target));
// Settings tabs (within settings view)
if (document.querySelectorAll('.settings-tab-btn').length) {
  function openSettingsTab(id) {
    document.querySelectorAll('.settings-tab-btn').forEach(b => b.classList.remove('active'));
    document.querySelectorAll('.settings-tab').forEach(t => t.classList.remove('active'));
    const btn = document.querySelector(`.settings-tab-btn[data-tab="${id}"]`);
    const panel = document.getElementById(id);
    if (btn) btn.classList.add('active');
    if (panel) panel.classList.add('active');
  }

  document.querySelectorAll('.settings-tab-btn').forEach(b => {
    b.addEventListener('click', (e) => {
      openSettingsTab(b.dataset.tab);
    });
  });

  // If URL hash present, open corresponding tab (e.g. #tab-lora)
  const h = location.hash.replace('#','');
  if (h && document.getElementById(h)) {
    openSettingsTab(h);
  } else {
    // default to profile tab
    openSettingsTab('tab-profile');
  }
}
function closeModal(id){ byId(id).classList.add('hidden'); }

}
