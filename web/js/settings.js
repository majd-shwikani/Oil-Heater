(function () {
  'use strict';

  var OH = window.OilHeater;
  var rt = OH.runtime;
  var STORAGE = OH.STORAGE;
  function $(id) { return document.getElementById(id); }

  var connectForm = $('connectForm');
  var brokerInput = $('brokerInput');
  var topicInput = $('topicInput');
  var userInput = $('userInput');
  var passInput = $('passInput');
  var connectBtn = $('connectBtn');
  var disconnectBtn = $('disconnectBtn');
  var forgetBtn = $('forgetBtn');
  var connError = $('connError');
  var settingsStatus = $('settingsStatus');

  function setStatus(message, cls) {
    settingsStatus.className = 'status-text' + (cls ? ' ' + cls : '');
    settingsStatus.textContent = message;
  }

  function refreshConnectionUi() {
    var busy = !!rt.client;
    brokerInput.disabled = busy;
    topicInput.disabled = busy;
    userInput.disabled = busy;
    passInput.disabled = busy;
    connectBtn.disabled = busy;
    disconnectBtn.disabled = !busy;
    connError.textContent = rt.connError || '';
    if (rt.clientConnected) {
      setStatus('Connected. Password stays in memory for this tab only.', 'is-ok');
    } else if (rt.client) {
      setStatus(rt.reconnecting ? 'Reconnecting...' : 'Connecting...', 'is-pending');
    } else {
      setStatus('Not connected.', '');
    }
  }

  connectForm.addEventListener('submit', function (ev) {
    ev.preventDefault();
    if (rt.client) return;
    OH.setConnError('');
    if (typeof mqtt === 'undefined') {
      OH.setConnError('MQTT.js failed to load.');
      return;
    }
    var broker = brokerInput.value.trim();
    var base = (topicInput.value.trim() || OH.DEFAULT_BASE_TOPIC).replace(/\/+$/, '');
    var user = userInput.value.trim();
    var pwd = passInput.value;
    if (!broker || !base || !user || !pwd) {
      OH.setConnError('Enter broker URL, base topic, username, and password.');
      return;
    }
    var urlObj;
    try {
      urlObj = new URL(broker);
    } catch (e) {
      OH.setConnError('Enter a valid wss:// broker URL.');
      return;
    }
    if (urlObj.protocol !== 'wss:') {
      OH.setConnError('Broker URL must start with wss:// (plain ws:// is not allowed).');
      return;
    }
    if (urlObj.username || urlObj.password) {
      OH.setConnError('Do not put credentials in the broker URL.');
      return;
    }
    if (base.length > 128 || !/^[A-Za-z0-9][A-Za-z0-9._\/-]*$/.test(base)) {
      OH.setConnError('Invalid base topic.');
      return;
    }
    brokerInput.value = broker;
    topicInput.value = base;
    OH.safeLocalSet(STORAGE.BROKER, broker);
    OH.safeLocalSet(STORAGE.TOPIC, base);
    OH.safeLocalSet(STORAGE.USER, user);
    passInput.value = '';
    OH.connect(broker, base, user, pwd);
    pwd = '';
  });

  disconnectBtn.addEventListener('click', function () {
    passInput.value = '';
    OH.disconnect();
  });

  forgetBtn.addEventListener('click', function () {
    OH.safeLocalRemove(STORAGE.BROKER);
    OH.safeLocalRemove(STORAGE.TOPIC);
    OH.safeLocalRemove(STORAGE.USER);
    brokerInput.value = '';
    topicInput.value = OH.DEFAULT_BASE_TOPIC;
    userInput.value = '';
    passInput.value = '';
    OH.setConnError('');
    setStatus(rt.client
      ? 'Saved info cleared. Connection stays active.'
      : 'Saved info cleared.', '');
  });

  OH.registerView('settings', {
    onShow: refreshConnectionUi,
    onConnectionChanged: refreshConnectionUi,
    onPageHide: function () { passInput.value = ''; }
  });

  brokerInput.value = OH.safeLocalGet(STORAGE.BROKER);
  topicInput.value = OH.safeLocalGet(STORAGE.TOPIC) || OH.DEFAULT_BASE_TOPIC;
  userInput.value = OH.safeLocalGet(STORAGE.USER);
  passInput.value = '';
  refreshConnectionUi();
})();
