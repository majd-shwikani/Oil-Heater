(function () {
  'use strict';

  var OH = window.OilHeater;
  var rt = OH.runtime;
  function $(id) { return document.getElementById(id); }

  var deviceNameEl = $('deviceName');
  var deviceIpEl = $('deviceIp');
  var fwTextEl = $('fwText');
  var uptimeTextEl = $('uptimeText');
  var rssiTextEl = $('rssiText');
  var stateFreshnessEl = $('stateFreshness');
  var lastStateAgeEl = $('lastStateAge');
  var stateCard = $('stateCard');
  var tSunEl = $('tSun');
  var tComEl = $('tCom');
  var tInEl = $('tIn');
  var tThresholdEl = $('tThreshold');
  var totalBurnedEl = $('totalBurned');
  var eventsList = $('eventsList');
  var controlsNote = $('controlsNote');
  var lastCommandEl = $('lastCommand');
  var cmdButtons = Array.prototype.slice.call(document.querySelectorAll('.cmd-btn'));

  function setIndicator(id, on, label) {
    var el = $(id);
    if (!el) return;
    el.className = 'badge ' + (on ? 'ok' : 'offline');
    el.textContent = label;
  }

  function renderState() {
    var s = rt.lastState;
    if (!s) {
      deviceNameEl.textContent = '—'; deviceIpEl.textContent = '—';
      fwTextEl.textContent = '—'; uptimeTextEl.textContent = '—'; rssiTextEl.textContent = '—';
      tSunEl.textContent = '—'; tComEl.textContent = '—'; tInEl.textContent = '—';
      tThresholdEl.textContent = '—'; totalBurnedEl.textContent = '—';
      var noStateLabels = {
        indGlobal: 'System Status: —',
        indStage1: 'Warming Pipes',
        indSolarHeater: 'Solar Energy and Heater',
        indStage2: 'No More Solar Energy',
        indStage3: 'Cooling Down',
        indPump: 'Pump',
        indHeater: 'Heater',
        indValve: 'Valve',
        indBurner: 'Burning Oil'
      };
      Object.keys(noStateLabels).forEach(function (id) {
        var el = $(id);
        el.className = 'badge';
        el.textContent = noStateLabels[id];
      });
      return;
    }
    deviceNameEl.textContent = s.host || '—';
    deviceIpEl.textContent = s.ip || '—';
    fwTextEl.textContent = s.fw || '—';
    uptimeTextEl.textContent = OH.formatUptime(s.uptime);
    rssiTextEl.textContent = s.rssi + ' dBm';
    tSunEl.textContent = OH.fixed2(s.t_sun) + ' °C';
    tComEl.textContent = OH.fixed2(s.t_com) + ' °C';
    tInEl.textContent = OH.fixed2(s.t_in) + ' °C';
    tThresholdEl.textContent = OH.fixed2(s.t_threshold) + ' °C';
    totalBurnedEl.textContent = OH.fixed2(s.total_burned);
    var pumpOn = !!s.pump;
    var heaterOn = !!s.heater;
    var valveOn = !!s.valve;
    var solarHeaterOn = pumpOn && heaterOn && !valveOn;
    var noSolarOn = pumpOn && heaterOn && valveOn;
    setIndicator('indGlobal', s.global, 'System Status: ' + (s.global ? 'ON' : 'OFF'));
    setIndicator('indStage1', s.stage_1, 'Warming Pipes');
    setIndicator('indSolarHeater', solarHeaterOn, 'Solar Energy and Heater');
    setIndicator('indStage2', noSolarOn, 'No More Solar Energy');
    setIndicator('indStage3', s.stage_3, 'Cooling Down');
    setIndicator('indPump', s.pump !== 0, 'Pump');
    setIndicator('indHeater', s.heater !== 0, 'Heater');
    setIndicator('indValve', s.valve !== 0, 'Valve');
    setIndicator('indBurner', s.burner !== 0, 'Burning Oil');
  }

  function updateControlAvailability() {
    var online = OH.isDeviceOnline();
    var otaLock = rt.otaUploading || rt.otaAwaitingReconnect;
    cmdButtons.forEach(function (btn) {
      btn.disabled = !rt.clientConnected || !online || otaLock;
    });
    if (rt.otaUploading) {
      controlsNote.textContent = 'Controls locked during firmware update.';
    } else if (rt.otaAwaitingReconnect) {
      controlsNote.textContent = 'Controls locked while the device restarts.';
    } else if (!rt.clientConnected) {
      controlsNote.textContent = 'Connect in Settings to enable controls.';
    } else if (!online) {
      controlsNote.textContent = 'Waiting for a fresh device heartbeat.';
    } else {
      controlsNote.textContent = '';
    }
  }

  function refresh() {
    var online = OH.isDeviceOnline();
    if (!rt.lastState) {
      stateFreshnessEl.textContent = 'No state';
      stateFreshnessEl.className = 'state-value is-stale';
      lastStateAgeEl.textContent = '—';
      stateCard.className = 'card stale';
    } else {
      stateFreshnessEl.textContent = online ? 'Live' : 'Stale';
      stateFreshnessEl.className = 'state-value ' + (online ? 'is-live' : 'is-stale');
      lastStateAgeEl.textContent = OH.ageSeconds(rt.lastStateAt) + 's ago';
      stateCard.className = online ? 'card' : 'card stale';
    }
    updateControlAvailability();
  }

  function handleEvents(textValue) {
    if (textValue.length > 4096) return;
    var parsed;
    try { parsed = JSON.parse(textValue); } catch (e) { return; }
    if (!parsed || typeof parsed !== 'object' || !Array.isArray(parsed.events)) return;
    var items = parsed.events.slice(0, 5);
    while (eventsList.firstChild) eventsList.removeChild(eventsList.firstChild);
    if (items.length === 0) {
      var li0 = document.createElement('li');
      var sp0 = document.createElement('span');
      sp0.className = 'evt-msg muted';
      sp0.textContent = 'No events yet.';
      li0.appendChild(sp0);
      eventsList.appendChild(li0);
      return;
    }
    items.forEach(function (ev) {
      if (!ev || typeof ev !== 'object') return;
      var li = document.createElement('li');
      var timeSpan = document.createElement('span');
      timeSpan.className = 'evt-time';
      timeSpan.textContent = OH.text(ev.t, 32) || '—';
      var msgSpan = document.createElement('span');
      msgSpan.className = 'evt-msg';
      msgSpan.textContent = OH.text(ev.m, 120) || '';
      li.appendChild(timeSpan);
      li.appendChild(msgSpan);
      eventsList.appendChild(li);
    });
  }

  cmdButtons.forEach(function (btn) {
    btn.addEventListener('click', function () {
      if (btn.disabled) return;
      var cmd = btn.getAttribute('data-cmd') || '';
      var confirmMsg = btn.getAttribute('data-confirm');
      if (confirmMsg && !window.confirm(confirmMsg)) return;
      if (!rt.clientConnected || !OH.isDeviceOnline() || rt.otaUploading || !rt.subscribedTopics) return;
      if (OH.publishText(rt.subscribedTopics.cmd, cmd)) {
        lastCommandEl.textContent = 'Last: ' + OH.text(cmd, 64) + ' at ' + OH.formatClock(Date.now());
      }
    });
  });

  OH.registerView('control', {
    onShow: function () {
      renderState();
      refresh();
    },
    onState: function () {
      renderState();
      refresh();
    },
    onEvents: handleEvents,
    onConnectionChanged: refresh,
    onDeviceChanged: refresh,
    onTick: refresh
  });

  renderState();
  refresh();
})();
