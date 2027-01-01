(function () {
  'use strict';

  var DEFAULT_BASE_TOPIC = 'oilheater/heater1';
  var HEARTBEAT_TIMEOUT_MS = 15000;
  var LS_BROKER = 'oilheater.broker';
  var LS_TOPIC = 'oilheater.topic';
  var LS_USER = 'oilheater.user';
  var LS_PASS = 'oilheater.pass';

  function $(id) { return document.getElementById(id); }

  var runtime = {
    client: null,
    clientConnected: false,
    subscribedTopics: null,
    deviceStatus: '',
    lastHeartbeatAt: null,
    lastStateAt: null,
    lastState: null,
    otaUploading: false,
    otaAwaitingReconnect: false,
    otaDoneAt: 0,
    connError: '',
    reconnecting: false
  };

  var views = {};
  var currentView = null;
  var revertingHash = false;
  var utf8Decoder = new TextDecoder('utf-8');

  function safeLocalGet(key) {
    try { return window.localStorage.getItem(key) || ''; } catch (e) { return ''; }
  }
  function safeLocalSet(key, value) {
    try { window.localStorage.setItem(key, value); } catch (e) { /* ignore */ }
  }
  function safeLocalRemove(key) {
    try { window.localStorage.removeItem(key); } catch (e) { /* ignore */ }
  }

  function topicsFor(base) {
    return {
      cmd: base + '/cmd', logcmd: base + '/logcmd', state: base + '/state',
      events: base + '/events', status: base + '/status', heartbeat: base + '/heartbeat',
      log: base + '/log', ota: base + '/ota', ota_status: base + '/ota_status',
      sim: base + '/sim'
    };
  }

  function text(str, max) {
    if (typeof str !== 'string') return '';
    return str.length > max ? str.slice(0, max) : str;
  }
  function finiteNum(v, fallback) {
    var n = Number(v);
    return Number.isFinite(n) ? n : (fallback || 0);
  }
  function fixed2(v) { return finiteNum(v, 0).toFixed(2); }
  function formatUptime(sec) {
    var s = Math.max(0, Math.floor(finiteNum(sec, 0)));
    var d = Math.floor(s / 86400); s %= 86400;
    var h = Math.floor(s / 3600); s %= 3600;
    var m = Math.floor(s / 60); s %= 60;
    if (d > 0) return d + 'd ' + h + 'h ' + m + 'm';
    if (h > 0) return h + 'h ' + m + 'm ' + s + 's';
    if (m > 0) return m + 'm ' + s + 's';
    return s + 's';
  }
  function pad2(n) { return n < 10 ? '0' + n : '' + n; }
  function formatClock(ms) {
    var d = new Date(ms);
    return pad2(d.getHours()) + ':' + pad2(d.getMinutes()) + ':' + pad2(d.getSeconds());
  }
  function formatStampForFile(ms) {
    var d = new Date(ms);
    return d.getFullYear() + pad2(d.getMonth() + 1) + pad2(d.getDate()) + '-' +
      pad2(d.getHours()) + pad2(d.getMinutes()) + pad2(d.getSeconds());
  }
  function ageSeconds(ms) { return Math.max(0, Math.floor((Date.now() - ms) / 1000)); }

  function setBadge(el, cls, label) {
    el.className = 'badge ' + cls;
    el.textContent = label;
  }

  function isHeartbeatFresh() {
    return runtime.lastHeartbeatAt !== null && (Date.now() - runtime.lastHeartbeatAt) <= HEARTBEAT_TIMEOUT_MS;
  }
  function isDeviceOnline() {
    return runtime.clientConnected && runtime.deviceStatus === 'online' && isHeartbeatFresh();
  }
  function heaterIsActive() {
    var s = runtime.lastState;
    if (!s) return true;
    return !!(s.global || s.stage_1 || s.stage_2 || s.stage_3 ||
      finiteNum(s.burner, 1) !== 0);
  }

  function deviceInfo() {
    if (!runtime.clientConnected) {
      return { cls: 'offline', label: 'Device offline', age: 'Not connected' };
    }
    if (runtime.deviceStatus === 'offline') {
      return { cls: 'offline', label: 'Device offline', age: 'No heartbeat' };
    }
    if (runtime.deviceStatus === 'online' && isHeartbeatFresh()) {
      return {
        cls: 'ok',
        label: 'Device online',
        age: 'Heartbeat ' + ageSeconds(runtime.lastHeartbeatAt) + 's ago'
      };
    }
    if (runtime.deviceStatus === 'online' && runtime.lastHeartbeatAt === null) {
      return { cls: 'warn', label: 'Waiting for heartbeat', age: 'No heartbeat yet' };
    }
    if (runtime.deviceStatus === 'online') {
      return {
        cls: 'warn',
        label: 'Stale / not responding',
        age: 'No heartbeat ' + ageSeconds(runtime.lastHeartbeatAt) + 's'
      };
    }
    return { cls: 'warn', label: 'Waiting for device', age: 'No status' };
  }

  function refreshHeader() {
    var connBadge = $('connBadge');
    var deviceBadge = $('deviceBadge');
    var heartbeatAgeEl = $('heartbeatAge');
    if (!connBadge || !deviceBadge || !heartbeatAgeEl) return;

    if (runtime.clientConnected) {
      setBadge(connBadge, 'ok', 'Connected');
    } else if (runtime.client) {
      setBadge(connBadge, 'warn', runtime.reconnecting ? 'Reconnecting...' : 'Connecting...');
    } else {
      setBadge(connBadge, 'offline', 'Disconnected');
    }
    var info = deviceInfo();
    setBadge(deviceBadge, info.cls, info.label);
    heartbeatAgeEl.textContent = info.age;
  }

  function normalizeState(obj) {
    var o = {};
    o.fw = text(obj.fw, 16) || '—';
    o.uptime = finiteNum(obj.uptime, 0);
    o.rssi = finiteNum(obj.rssi, 0);
    o.ip = text(obj.ip, 64) || '—';
    o.host = text(obj.host, 64) || '—';
    o.t_com = finiteNum(obj.t_com, 0);
    o.t_sun = finiteNum(obj.t_sun, 0);
    o.t_in = finiteNum(obj.t_in, 0);
    o.t_threshold = finiteNum(obj.t_threshold, 0);
    o.total_burned = finiteNum(obj.total_burned, 0);
    o.stage_1 = obj.stage_1 === true;
    o.stage_2 = obj.stage_2 === true;
    o.stage_3 = obj.stage_3 === true;
    o.global = obj.global === true;
    o.bedroom = finiteNum(obj.bedroom, 0);
    o.debug = obj.debug === true;
    o.pump = finiteNum(obj.pump, 0) !== 0 ? 1 : 0;
    o.heater = finiteNum(obj.heater, 0) !== 0 ? 1 : 0;
    o.valve = finiteNum(obj.valve, 0) !== 0 ? 1 : 0;
    o.burner = finiteNum(obj.burner, 0) !== 0 ? 1 : 0;
    o.sim = obj.sim === true;
    o.sim_button = finiteNum(obj.sim_button, 0) !== 0;
    return o;
  }

  function payloadBytes(payload) {
    if (payload instanceof Uint8Array) return payload;
    if (payload && payload.buffer) {
      return new Uint8Array(payload.buffer, payload.byteOffset || 0, payload.byteLength || 0);
    }
    return new Uint8Array();
  }
  function decodeTextPayload(payload) {
    if (typeof payload === 'string') return payload;
    try { return utf8Decoder.decode(payloadBytes(payload)); } catch (e) { return ''; }
  }

  function publishText(topic, payload, onError) {
    if (!runtime.client || !runtime.clientConnected) {
      if (onError) onError('not connected');
      return false;
    }
    try {
      runtime.client.publish(topic, payload, { qos: 0, retain: false }, function (err) {
        if (err && onError) onError('publish failed');
      });
      return true;
    } catch (e) {
      if (onError) onError('publish failed');
      return false;
    }
  }

  function publishBinary(topic, bytes, onError) {
    if (!runtime.client || !runtime.clientConnected) {
      if (onError) onError('not connected');
      return false;
    }
    try {
      runtime.client.publish(topic, bytes, { qos: 0, retain: false }, function (err) {
        if (err && onError) onError('publish failed');
      });
      return true;
    } catch (e) {
      if (onError) onError('publish failed');
      return false;
    }
  }

  function randomClientId() {
    var rand = '';
    try {
      var arr = new Uint32Array(2);
      window.crypto.getRandomValues(arr);
      rand = arr[0].toString(16) + arr[1].toString(16);
    } catch (e) {
      rand = Math.floor(Math.random() * 0xFFFFFFFF).toString(16) +
        Math.floor(Math.random() * 0xFFFFFFFF).toString(16);
    }
    return 'oilheater-web-' + rand;
  }

  function describeConnError(err) {
    var s = '';
    try {
      s = String((err && (err.code || err.message)) || '').toLowerCase();
    } catch (e) { s = ''; }
    if (s.indexOf('not authori') !== -1 || s.indexOf('bad user') !== -1 || s.indexOf('bad username') !== -1) {
      return 'Authentication failed. Check the web username and password.';
    }
    if (s.indexOf('timeout') !== -1) return 'Connection timed out.';
    if (s.indexOf('refused') !== -1) return 'Connection refused.';
    if (s.indexOf('websocket') !== -1 || s.indexOf('network') !== -1) return 'Network or WebSocket error.';
    return 'Connection failed. Check broker URL, network, and credentials.';
  }

  function dispatch(method, arg) {
    Object.keys(views).forEach(function (name) {
      var view = views[name];
      if (view && typeof view[method] === 'function') view[method](arg);
    });
  }

  function notifyConnection() {
    refreshHeader();
    dispatch('onConnectionChanged');
  }

  function notifyDevice() {
    refreshHeader();
    dispatch('onDeviceChanged');
  }

  function setConnError(message) {
    runtime.connError = message || '';
    notifyConnection();
  }

  function cleanupDisconnectedState() {
    runtime.clientConnected = false;
    runtime.deviceStatus = '';
    runtime.lastHeartbeatAt = null;
  }

  function handleClientMessage(topic, payload) {
    if (!runtime.subscribedTopics) return;
    if (topic === runtime.subscribedTopics.log) {
      dispatch('onLog', payload);
      return;
    }
    var textValue = decodeTextPayload(payload);
    if (topic === runtime.subscribedTopics.state) {
      if (textValue.length > 4096) return;
      var parsed;
      try { parsed = JSON.parse(textValue); } catch (e) { return; }
      if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) return;
      var s = normalizeState(parsed);
      runtime.lastState = s;
      runtime.lastStateAt = Date.now();
      dispatch('onState', s);
      notifyDevice();
    } else if (topic === runtime.subscribedTopics.events) {
      dispatch('onEvents', textValue);
    } else if (topic === runtime.subscribedTopics.status) {
      var s2 = textValue.trim();
      if (s2 === 'online') {
        runtime.deviceStatus = 'online';
      } else if (s2 === 'offline') {
        runtime.deviceStatus = 'offline';
        runtime.lastHeartbeatAt = null;
      } else {
        return;
      }
      notifyDevice();
    } else if (topic === runtime.subscribedTopics.heartbeat) {
      if (textValue.length > 1024) return;
      runtime.lastHeartbeatAt = Date.now();
      if (runtime.clientConnected && runtime.deviceStatus !== 'online') runtime.deviceStatus = 'online';
      notifyDevice();
    } else if (topic === runtime.subscribedTopics.ota_status) {
      dispatch('onOtaStatus', textValue);
    }
  }

  function connect(broker, base, user, pwd) {
    if (runtime.client) return false;
    if (typeof mqtt === 'undefined') {
      setConnError('MQTT.js failed to load.');
      return false;
    }
    var topics = topicsFor(base);
    runtime.subscribedTopics = topics;
    runtime.reconnecting = false;
    runtime.connError = '';

    var options = {
      clientId: randomClientId(),
      username: user,
      password: pwd,
      clean: true,
      keepalive: 30,
      reconnectPeriod: 5000,
      connectTimeout: 10000,
      resubscribe: false
    };
    pwd = '';
    var c;
    try {
      c = mqtt.connect(broker, options);
    } catch (e) {
      runtime.subscribedTopics = null;
      setConnError('Connection failed. Check broker URL, network, and credentials.');
      return false;
    }
    runtime.client = c;
    notifyConnection();
    notifyDevice();

    c.on('connect', function () {
      if (c !== runtime.client) return;
      runtime.clientConnected = true;
      runtime.reconnecting = false;
      runtime.connError = '';
      runtime.lastHeartbeatAt = null;
      runtime.deviceStatus = '';
      dispatch('onMqttConnect');
      c.subscribe([
        topics.state, topics.status, topics.events,
        topics.heartbeat, topics.log, topics.ota_status
      ], { qos: 0 }, function (err) {
        if (c !== runtime.client) return;
        if (err) setConnError('Subscription failed.');
      });
      notifyConnection();
      notifyDevice();
    });

    c.on('message', function (topic, payload) {
      if (c !== runtime.client) return;
      handleClientMessage(topic, payload);
    });

    c.on('error', function (err) {
      if (c !== runtime.client) return;
      setConnError(describeConnError(err));
    });

    c.on('close', function () {
      if (c !== runtime.client) return;
      var wasOtaAwaiting = runtime.otaAwaitingReconnect;
      cleanupDisconnectedState();
      dispatch('onConnectionLost', false);
      if (!wasOtaAwaiting && !runtime.connError) {
        runtime.connError = 'Connection lost. Reconnecting...';
      }
      notifyConnection();
      notifyDevice();
    });

    c.on('reconnect', function () {
      if (c !== runtime.client) return;
      runtime.reconnecting = true;
      notifyConnection();
    });
    return true;
  }

  function disconnect() {
    var c = runtime.client;
    if (!c) {
      cleanupDisconnectedState();
      dispatch('onConnectionLost', true);
      runtime.subscribedTopics = null;
      runtime.connError = '';
      runtime.reconnecting = false;
      notifyConnection();
      notifyDevice();
      return;
    }
    dispatch('onDisconnectRequested');
    runtime.otaAwaitingReconnect = false;
    runtime.client = null;
    cleanupDisconnectedState();
    dispatch('onConnectionLost', true);
    runtime.subscribedTopics = null;
    runtime.reconnecting = false;
    try {
      if (c.options) c.options.password = '';
    } catch (e) { /* ignore */ }
    try { c.end(true); } catch (e) { /* ignore */ }
    runtime.connError = '';
    notifyConnection();
    notifyDevice();
  }

  function registerView(name, handlers) {
    views[name] = handlers || {};
  }

  function parseRoute() {
    var raw = window.location.hash || '';
    var name = raw.replace(/^#\/?/, '').split(/[?#]/)[0];
    if (!name) return null;
    if (name === 'control' || name === 'settings' || name === 'admin') return name;
    return 'control';
  }

  function replaceHash(name) {
    var hash = '#/' + name;
    try {
      window.history.replaceState(null, '', hash);
    } catch (e) {
      revertingHash = true;
      window.location.hash = hash;
    }
  }

  function updateNav(name) {
    var tabs = document.querySelectorAll('.tab[data-tab]');
    for (var i = 0; i < tabs.length; i++) {
      var tab = tabs[i];
      var active = tab.getAttribute('data-tab') === name;
      tab.classList.toggle('active', active);
      if (active) tab.setAttribute('aria-current', 'page');
      else tab.removeAttribute('aria-current');
    }
    document.title = 'Oil Heater — ' + name.charAt(0).toUpperCase() + name.slice(1);
  }

  function activate(name) {
    if (name === currentView) {
      var same = views[name];
      if (same && typeof same.onShow === 'function') same.onShow();
      return;
    }
    var cur = currentView ? views[currentView] : null;
    if (cur && typeof cur.beforeHide === 'function' && cur.beforeHide() === false) {
      if (currentView) replaceHash(currentView);
      return;
    }
    if (cur && typeof cur.onHide === 'function') cur.onHide();
    currentView = name;

    var sections = document.querySelectorAll('[data-view]');
    for (var i = 0; i < sections.length; i++) {
      sections[i].hidden = sections[i].getAttribute('data-view') !== name;
    }
    updateNav(name);

    var next = views[name];
    if (next && typeof next.onShow === 'function') next.onShow();
  }

  function autoConnectFromStorage() {
    if (runtime.client) return;
    var broker = safeLocalGet(LS_BROKER);
    var base = safeLocalGet(LS_TOPIC) || DEFAULT_BASE_TOPIC;
    var user = safeLocalGet(LS_USER);
    var pwd = safeLocalGet(LS_PASS);
    if (!broker || !user || !pwd) return;
    try {
      if (new URL(broker).protocol !== 'wss:') return;
    } catch (e) { return; }
    connect(broker, base, user, pwd);
    pwd = '';
  }

  function handlePageHide() {
    dispatch('onPageHide');
  }

  function start() {
    refreshHeader();
    var initial = parseRoute();
    if (!initial) {
      var hasConfig = !!(safeLocalGet(LS_BROKER) || safeLocalGet(LS_USER));
      initial = hasConfig ? 'control' : 'settings';
      replaceHash(initial);
    }
    activate(initial);
    notifyConnection();
    notifyDevice();

    window.addEventListener('hashchange', function () {
      if (revertingHash) {
        revertingHash = false;
        return;
      }
      var route = parseRoute();
      activate(route || 'control');
    });

    window.setInterval(function () {
      refreshHeader();
      dispatch('onTick');
    }, 1000);

    window.addEventListener('pagehide', handlePageHide);
    window.addEventListener('beforeunload', handlePageHide);

    if (typeof mqtt === 'undefined') {
      setConnError('MQTT.js failed to load.');
      return;
    }
    autoConnectFromStorage();
  }

  window.OilHeater = {
    runtime: runtime,
    DEFAULT_BASE_TOPIC: DEFAULT_BASE_TOPIC,
    STORAGE: { BROKER: LS_BROKER, TOPIC: LS_TOPIC, USER: LS_USER, PASS: LS_PASS },
    safeLocalGet: safeLocalGet,
    safeLocalSet: safeLocalSet,
    safeLocalRemove: safeLocalRemove,
    text: text,
    finiteNum: finiteNum,
    fixed2: fixed2,
    formatUptime: formatUptime,
    formatClock: formatClock,
    formatStampForFile: formatStampForFile,
    ageSeconds: ageSeconds,
    setBadge: setBadge,
    isHeartbeatFresh: isHeartbeatFresh,
    isDeviceOnline: isDeviceOnline,
    heaterIsActive: heaterIsActive,
    deviceInfo: deviceInfo,
    payloadBytes: payloadBytes,
    publishText: publishText,
    publishBinary: publishBinary,
    setConnError: setConnError,
    connect: connect,
    disconnect: disconnect,
    registerView: registerView,
    start: start,
    refreshHeader: refreshHeader,
    notifyConnection: notifyConnection,
    notifyDevice: notifyDevice
  };
})();
