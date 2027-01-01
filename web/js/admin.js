(function () {
  'use strict';

  var OH = window.OilHeater;
  var rt = OH.runtime;
  function $(id) { return document.getElementById(id); }

  var LOG_KEEPALIVE_MS = 15000;
  var LOG_MAX_LINES = 2000;
  var LOG_MAX_BYTES = 102400;
  var OTA_CHUNK_SIZE = 900;
  var OTA_MAX_FIRMWARE = 1048576;
  var OTA_WINDOW_CHUNKS = 4;
  var OTA_MIN_SEND_INTERVAL_MS = 125;
  var OTA_START_TIMEOUT_MS = 10000;
  var OTA_ACK_TIMEOUT_MS = 2000;
  var OTA_MAX_RETRIES = 5;
  var OTA_DONE_TIMEOUT_MS = 10000;
  var OTA_RECONNECT_GUIDANCE_MS = 90000;

  var adminOnlineBadge = $('adminOnlineBadge');
  var adminFw = $('adminFw');
  var adminHeater = $('adminHeater');
  var adminNote = $('adminNote');
  var logStatus = $('logStatus');
  var logStartBtn = $('logStartBtn');
  var logStopBtn = $('logStopBtn');
  var logPauseBtn = $('logPauseBtn');
  var logClearBtn = $('logClearBtn');
  var logCopyBtn = $('logCopyBtn');
  var logDownloadBtn = $('logDownloadBtn');
  var consoleEl = $('console');
  var otaFileInput = $('otaFile');
  var otaFlashBtn = $('otaFlashBtn');
  var otaCancelBtn = $('otaCancelBtn');
  var otaFileName = $('otaFileName');
  var otaProgressBar = $('otaProgressBar');
  var otaProgressText = $('otaProgressText');
  var otaStatusText = $('otaStatusText');
  var otaDeviceStatus = $('otaDeviceStatus');
  var otaNote = $('otaNote');

  var simStatusBadge = $('simStatusBadge');
  var simBanner = $('simBanner');
  var simToggleBtn = $('simToggleBtn');
  var simToggleLabel = $('simToggleLabel');
  var simTSun = $('simTSun');
  var simTCom = $('simTCom');
  var simTIn = $('simTIn');
  var simThreshold = $('simThreshold');
  var simApplyTempsBtn = $('simApplyTempsBtn');
  var simBurnerBtn = $('simBurnerBtn');
  var simButtonBtn = $('simButtonBtn');
  var simLastCommand = $('simLastCommand');

  var simInputsEdited = false;
  var simPendingApply = null;

  var logStreamActive = false;
  var logPaused = false;
  var logKeepAliveTimer = null;
  var logLineBuffer = '';
  var logDecoder = null;
  var logLines = [];
  var logStoredBytes = 0;

  var otaSelectedFile = null;
  var otaTicker = null;
  var otaSession = null;
  var otaReconnectWarned = false;

  function setLogStatus(label, cls) {
    logStatus.className = 'badge' + (cls ? ' ' + cls : '');
    logStatus.textContent = label;
  }

  function stopLogKeepAlive() {
    if (logKeepAliveTimer !== null) {
      window.clearInterval(logKeepAliveTimer);
      logKeepAliveTimer = null;
    }
  }

  function updateLogButtons() {
    var online = OH.isDeviceOnline();
    var otaLock = rt.otaUploading || rt.otaAwaitingReconnect;
    logStartBtn.disabled = !rt.clientConnected || !online || otaLock || logStreamActive;
    logStopBtn.disabled = !logStreamActive;
    logPauseBtn.disabled = !logStreamActive;
    logPauseBtn.textContent = logPaused ? 'Resume' : 'Pause';
    logClearBtn.disabled = false;
    logCopyBtn.disabled = logLines.length === 0;
    logDownloadBtn.disabled = logLines.length === 0;
  }

  function updateOtaUi() {
    var hasFile = !!otaSelectedFile;
    var sizeOk = hasFile && otaSelectedFile.size > 0 && otaSelectedFile.size <= OTA_MAX_FIRMWARE;
    var active = rt.otaUploading;
    var online = OH.isDeviceOnline();

    otaFileInput.disabled = active;
    otaFlashBtn.disabled = active || rt.otaAwaitingReconnect || !hasFile || !sizeOk ||
      !online || OH.heaterIsActive() || !rt.lastState;
    otaCancelBtn.disabled = !active;

    if (hasFile) {
      otaFileName.textContent = OH.text(otaSelectedFile.name, 120) + ' · ' + otaSelectedFile.size + ' bytes' +
        (sizeOk ? '' : ' · invalid size');
    } else {
      otaFileName.textContent = 'No file selected.';
    }

    if (rt.otaAwaitingReconnect) {
      otaNote.textContent = 'Waiting for device to reconnect. Keep this tab open.';
    } else if (active) {
      otaNote.textContent = 'Update in progress. Keep this tab open.';
    } else if (!hasFile) {
      otaNote.textContent = 'Select a firmware .bin file. Heater must be OFF before flashing.';
    } else if (!sizeOk) {
      otaNote.textContent = 'File must be 1 byte to 1 MiB.';
    } else if (!rt.clientConnected) {
      otaNote.textContent = 'Connect in Settings to flash.';
    } else if (!online) {
      otaNote.textContent = 'Waiting for a fresh device heartbeat.';
    } else if (!rt.lastState) {
      otaNote.textContent = 'Waiting for device state.';
    } else if (OH.heaterIsActive()) {
      otaNote.textContent = 'Turn the heater OFF before flashing.';
    } else {
      otaNote.textContent = 'Ready. Keep this tab open during upload.';
    }
  }

  function updateAdmin() {
    if (!rt.clientConnected) {
      if (logStreamActive) stopLogStreamLocal('Stopped: disconnected', false);
    } else if (!OH.isDeviceOnline()) {
      if (logStreamActive) stopLogStreamLocal('Stopped: device offline', true);
    }

    var info = OH.deviceInfo();
    OH.setBadge(adminOnlineBadge, info.cls, info.label);
    adminFw.textContent = rt.lastState ? rt.lastState.fw : '—';
    if (!rt.lastState) {
      adminHeater.textContent = '—';
      adminHeater.className = '';
    } else if (OH.heaterIsActive()) {
      adminHeater.textContent = 'Active';
      adminHeater.className = 'is-active';
    } else {
      adminHeater.textContent = 'Idle';
      adminHeater.className = 'is-idle';
    }

    if (!rt.clientConnected) {
      adminNote.textContent = 'Connect in Settings to enable logs, OTA and simulation.';
    } else if (!OH.isDeviceOnline()) {
      adminNote.textContent = 'Waiting for a fresh device heartbeat.';
    } else if (rt.otaUploading) {
      adminNote.textContent = 'Firmware update in progress.';
    } else if (rt.otaAwaitingReconnect) {
      adminNote.textContent = 'Waiting for device to restart.';
    } else {
      adminNote.textContent = '';
    }

    updateLogButtons();
    updateOtaUi();
    updateSimUi();
  }

  function simCanPublish() {
    return !!(rt.clientConnected && OH.isDeviceOnline() &&
      !rt.otaUploading && !rt.otaAwaitingReconnect && rt.subscribedTopics && rt.subscribedTopics.sim);
  }

  function simNote(textValue) {
    simLastCommand.textContent = 'Last: ' + OH.text(textValue, 80) + ' at ' + OH.formatClock(Date.now());
  }

  function publishSim(payload, label) {
    if (!simCanPublish()) return false;
    var ok = OH.publishText(rt.subscribedTopics.sim, JSON.stringify(payload));
    if (ok) simNote(label);
    return ok;
  }

  function simNumInput(el, fallback) {
    var v = parseFloat(el.value);
    return Number.isFinite(v) ? v : fallback;
  }

  function setSimNum(el, v) {
    if (document.activeElement === el) return;
    var n = OH.finiteNum(v, 0);
    el.value = (Math.round(n * 10) / 10).toString();
  }

  function simStateMatchesPending(s) {
    if (!simPendingApply) return false;
    return Math.abs(s.t_sun - simPendingApply.t_sun) < 0.11 &&
      Math.abs(s.t_com - simPendingApply.t_com) < 0.11 &&
      Math.abs(s.t_in - simPendingApply.t_in) < 0.11 &&
      Math.abs(s.t_threshold - simPendingApply.threshold) < 0.11;
  }

  function updateSimUi() {
    var s = rt.lastState;
    var online = simCanPublish();
    var active = !!(s && s.sim);
    var burner = !!(s && s.burner);
    var button = !!(s && s.sim_button);

    OH.setBadge(simStatusBadge, active ? 'warn' : 'offline', active ? 'Simulation ON' : 'Simulation OFF');
    if (active) {
      simBanner.className = 'sim-banner is-on';
      simBanner.textContent = 'Simulation is ON. Real sensors, burner input and button are ignored and all outputs are physically OFF.';
    } else {
      simBanner.className = 'sim-banner';
      simBanner.textContent = 'Simulation is OFF. The device uses its real sensors, burner input and button.';
    }

    simToggleBtn.disabled = !online;
    simToggleBtn.className = 'btn' + (active ? ' danger' : ' primary');
    simToggleLabel.textContent = active ? 'Disable Simulation' : 'Enable Simulation';

    var manualEnabled = online && active;
    [simTSun, simTCom, simTIn, simThreshold, simApplyTempsBtn, simBurnerBtn, simButtonBtn].forEach(function (el) {
      el.disabled = !manualEnabled;
    });

    simBurnerBtn.textContent = 'Burner: ' + (burner ? 'ON' : 'OFF');
    simButtonBtn.textContent = 'Main switch: ' + (button ? 'HIGH (pressed)' : 'LOW (released)');

    if (!active) {
      simInputsEdited = false;
      simPendingApply = null;
    }

    if (s && active) {
      if (simPendingApply && simStateMatchesPending(s)) simPendingApply = null;
      if (!simInputsEdited && !simPendingApply) {
        setSimNum(simTSun, s.t_sun);
        setSimNum(simTCom, s.t_com);
        setSimNum(simTIn, s.t_in);
        setSimNum(simThreshold, s.t_threshold);
      }
    }
  }

  function handleLogChunk(payload) {
    if (!logStreamActive) return;
    var str = '';
    try {
      if (typeof payload === 'string') {
        str = payload;
      } else {
        if (!logDecoder) logDecoder = new TextDecoder('utf-8');
        str = logDecoder.decode(OH.payloadBytes(payload), { stream: true });
      }
    } catch (e) {
      return;
    }
    if (!str) return;
    logLineBuffer += str;
    if (logLineBuffer.length > 16384) {
      var overflow = logLineBuffer.slice(0, logLineBuffer.length - 8192);
      logLineBuffer = logLineBuffer.slice(logLineBuffer.length - 8192);
      appendLogLine(overflow.replace(/\r+$/, ''));
    }
    var nl;
    while ((nl = logLineBuffer.indexOf('\n')) !== -1) {
      var line = logLineBuffer.slice(0, nl);
      logLineBuffer = logLineBuffer.slice(nl + 1);
      if (line.charAt(line.length - 1) === '\r') line = line.slice(0, -1);
      appendLogLine(line);
    }
  }

  function appendLogLine(lineText) {
    lineText = OH.text(lineText, 4096);
    var lineEl = document.createElement('span');
    lineEl.className = 'log-line';
    var tsEl = document.createElement('span');
    tsEl.className = 'log-ts';
    tsEl.textContent = '[' + OH.formatClock(Date.now()) + '] ';
    var bodyEl = document.createElement('span');
    bodyEl.className = 'log-text';
    bodyEl.textContent = lineText;
    lineEl.appendChild(tsEl);
    lineEl.appendChild(bodyEl);
    consoleEl.appendChild(lineEl);
    logLines.push(lineText);
    logStoredBytes += lineText.length + 1;
    while (logLines.length > LOG_MAX_LINES || logStoredBytes > LOG_MAX_BYTES) {
      var removed = logLines.shift();
      logStoredBytes -= removed.length + 1;
      if (consoleEl.firstChild) consoleEl.removeChild(consoleEl.firstChild);
    }
    if (!logPaused) consoleEl.scrollTop = consoleEl.scrollHeight;
    logCopyBtn.disabled = logLines.length === 0;
    logDownloadBtn.disabled = logLines.length === 0;
  }

  function clearLogOutput() {
    while (consoleEl.firstChild) consoleEl.removeChild(consoleEl.firstChild);
    logLines = [];
    logStoredBytes = 0;
    logLineBuffer = '';
    logDecoder = null;
    updateLogButtons();
  }

  function flushLogRemainder() {
    if (logDecoder) {
      try {
        var tail = logDecoder.decode();
        if (tail) logLineBuffer += tail;
      } catch (e) { /* ignore */ }
      logDecoder = null;
    }
    if (logLineBuffer.length > 0) {
      var line = logLineBuffer.replace(/\r+$/, '');
      logLineBuffer = '';
      if (line.length > 0) appendLogLine(line);
    }
  }

  function startLogStream() {
    if (!rt.clientConnected || !OH.isDeviceOnline() || rt.otaUploading || !rt.subscribedTopics) return;
    if (logStreamActive) return;
    clearLogOutput();
    logLineBuffer = '';
    logDecoder = new TextDecoder('utf-8');
    logPaused = false;
    logStreamActive = true;
    setLogStatus('Streaming', 'ok');
    OH.publishText(rt.subscribedTopics.logcmd, 'ON');
    stopLogKeepAlive();
    logKeepAliveTimer = window.setInterval(function () {
      if (!logStreamActive) return;
      if (!rt.clientConnected || !OH.isDeviceOnline()) {
        stopLogStreamLocal(rt.clientConnected ? 'Stopped: device offline' : 'Stopped: disconnected', rt.clientConnected);
        return;
      }
      OH.publishText(rt.subscribedTopics.logcmd, 'ON');
    }, LOG_KEEPALIVE_MS);
    updateAdmin();
  }

  function stopLogStreamLocal(statusMessage, publishOff) {
    if (!logStreamActive && logKeepAliveTimer === null) return;
    stopLogKeepAlive();
    if (logStreamActive) {
      flushLogRemainder();
      if (publishOff && rt.clientConnected && rt.subscribedTopics) {
        OH.publishText(rt.subscribedTopics.logcmd, 'OFF');
      }
    }
    logStreamActive = false;
    setLogStatus('Idle', '');
    if (statusMessage) setLogStatus(statusMessage, 'warn');
    updateAdmin();
  }

  function stopLogStreamingByUser() {
    if (!logStreamActive) return;
    flushLogRemainder();
    if (rt.clientConnected && rt.subscribedTopics) OH.publishText(rt.subscribedTopics.logcmd, 'OFF');
    stopLogKeepAlive();
    logStreamActive = false;
    setLogStatus('Idle', '');
    updateAdmin();
  }

  function exportLogText() {
    if (logLines.length === 0) return '';
    return logLines.join('\n') + '\n';
  }

  function crc32(bytes) {
    var crc = 0xFFFFFFFF;
    for (var i = 0; i < bytes.length; i++) {
      crc ^= bytes[i];
      for (var j = 0; j < 8; j++) {
        crc = (crc >>> 1) ^ ((crc & 1) ? 0xEDB88320 : 0);
      }
    }
    return (crc ^ 0xFFFFFFFF) >>> 0;
  }

  function readFileAsArrayBuffer(file) {
    return new Promise(function (resolve, reject) {
      var reader = new FileReader();
      reader.onload = function () { resolve(reader.result); };
      reader.onerror = function () { reject(new Error('read failed')); };
      reader.readAsArrayBuffer(file);
    });
  }

  function makeStartPacket(size, crc) {
    var p = new Uint8Array(9);
    var dv = new DataView(p.buffer);
    dv.setUint8(0, 0x01);
    dv.setUint32(1, size >>> 0, true);
    dv.setUint32(5, crc >>> 0, true);
    return p;
  }

  function makeDataPacket(fileBytes, offset, length) {
    var p = new Uint8Array(5 + length);
    var dv = new DataView(p.buffer);
    dv.setUint8(0, 0x02);
    dv.setUint32(1, offset >>> 0, true);
    p.set(fileBytes.subarray(offset, offset + length), 5);
    return p;
  }

  function setOtaProgress(acked, size) {
    var pct = size > 0 ? Math.min(100, Math.max(0, (acked / size) * 100)) : 0;
    otaProgressBar.style.width = pct.toFixed(1) + '%';
    otaProgressText.textContent = pct.toFixed(0) + '% — ' + acked + ' / ' + size + ' bytes';
  }

  function stopOtaTicker() {
    if (otaTicker !== null) {
      window.clearInterval(otaTicker);
      otaTicker = null;
    }
  }

  function failOta(message) {
    stopOtaTicker();
    rt.otaUploading = false;
    otaSession = null;
    otaProgressBar.style.width = '0%';
    otaStatusText.textContent = 'Update failed: ' + message;
    otaProgressText.textContent = 'Failed';
    updateAdmin();
  }

  function otaTick() {
    if (!otaSession) return;
    var s = otaSession;
    var now = Date.now();
    if (!rt.clientConnected) {
      failOta('connection lost');
      return;
    }
    if (s.phase === 'waitingReady') {
      if (now - s.startedAt > OTA_START_TIMEOUT_MS) failOta('timed out waiting for READY from device');
      return;
    }
    if (s.phase !== 'uploading') return;

    if (s.acknowledgedOffset >= s.size && s.sentOffset >= s.size) {
      if (now - s.lastAckAt > OTA_DONE_TIMEOUT_MS) failOta('timed out waiting for completion');
      return;
    }

    var windowBytes = OTA_WINDOW_CHUNKS * OTA_CHUNK_SIZE;
    var canSend = s.sentOffset < s.size && (s.sentOffset - s.acknowledgedOffset) < windowBytes;
    if (canSend) {
      if (now - s.lastSendAt >= OTA_MIN_SEND_INTERVAL_MS) {
        var len = Math.min(OTA_CHUNK_SIZE, s.size - s.sentOffset);
        var packet = makeDataPacket(s.bytes, s.sentOffset, len);
        var ok = OH.publishBinary(rt.subscribedTopics.ota, packet, function () {
          if (otaSession === s) failOta('publish failed during upload');
        });
        if (!ok) {
          failOta('not connected');
          return;
        }
        s.sentOffset += len;
        s.lastSendAt = now;
        otaProgressText.textContent = otaProgressText.textContent.split(' — ')[0] +
          ' — ' + s.acknowledgedOffset + ' / ' + s.size + ' bytes (sent ' + s.sentOffset + ')';
      }
      return;
    }

    var windowFull = s.sentOffset >= s.size || (s.sentOffset - s.acknowledgedOffset) >= windowBytes;
    if (windowFull && s.acknowledgedOffset < s.size && now - s.lastAckAt > OTA_ACK_TIMEOUT_MS) {
      s.retries++;
      if (s.retries > OTA_MAX_RETRIES) {
        failOta('device stopped acknowledging chunks');
        return;
      }
      s.sentOffset = s.acknowledgedOffset;
      s.lastSendAt = 0;
      s.lastAckAt = now;
      otaStatusText.textContent = 'No ACK received; resending from acknowledged offset (' +
        s.retries + '/' + OTA_MAX_RETRIES + ').';
    }
  }

  function handleOtaStatusText(textValue) {
    var raw = textValue.trim();
    if (raw.length > 64) raw = raw.slice(0, 64);
    otaDeviceStatus.textContent = raw ? 'Device: ' + raw : '';
    var m;
    if ((m = /^READY\s+(\d+)$/.exec(raw))) {
      if (!rt.otaUploading || !otaSession) return;
      var readySize = parseInt(m[1], 10);
      if (otaSession.phase !== 'waitingReady') return;
      if (!Number.isFinite(readySize) || readySize !== otaSession.size) {
        failOta('device reported unexpected firmware size');
        return;
      }
      var s = otaSession;
      s.phase = 'uploading';
      s.acknowledgedOffset = 0;
      s.sentOffset = 0;
      s.retries = 0;
      s.lastSendAt = 0;
      s.lastAckAt = Date.now();
      s.startedAt = Date.now();
      otaStatusText.textContent = 'Uploading firmware. Keep this tab open.';
      setOtaProgress(0, s.size);
      return;
    }
    if ((m = /^ACK\s+(\d+)$/.exec(raw))) {
      if (!rt.otaUploading || !otaSession || otaSession.phase !== 'uploading') return;
      var s2 = otaSession;
      var ack = parseInt(m[1], 10);
      if (!Number.isFinite(ack) || ack < 0 || ack > s2.size) return;
      if (ack > s2.acknowledgedOffset) {
        s2.acknowledgedOffset = ack;
        s2.retries = 0;
        s2.lastAckAt = Date.now();
        if (s2.sentOffset < ack) s2.sentOffset = ack;
        setOtaProgress(ack, s2.size);
      } else if (ack < s2.acknowledgedOffset) {
        s2.sentOffset = s2.acknowledgedOffset;
        s2.retries++;
        s2.lastAckAt = Date.now();
        if (s2.retries > OTA_MAX_RETRIES) failOta('device acknowledgement regressed');
      }
      return;
    }
    if ((m = /^DONE\s+(\d+)$/.exec(raw))) {
      if (!rt.otaUploading || !otaSession) return;
      var doneSize = parseInt(m[1], 10);
      if (!Number.isFinite(doneSize) || doneSize !== otaSession.size) {
        failOta('device reported unexpected completed size');
        return;
      }
      stopOtaTicker();
      rt.otaUploading = false;
      otaSession = null;
      rt.otaAwaitingReconnect = true;
      rt.otaDoneAt = Date.now();
      otaReconnectWarned = false;
      setOtaProgress(doneSize, doneSize);
      otaProgressText.textContent = '100% — ' + doneSize + ' / ' + doneSize + ' bytes';
      otaStatusText.textContent = 'Update complete — waiting for device to reconnect...';
      updateAdmin();
      return;
    }
    if (raw === 'ABORTED') {
      if (rt.otaUploading) {
        stopOtaTicker();
        rt.otaUploading = false;
        otaSession = null;
        otaStatusText.textContent = 'Aborted by device.';
        otaProgressText.textContent = 'Aborted';
        updateAdmin();
      }
      return;
    }
    if (raw.indexOf('ERROR') === 0) {
      if (rt.otaUploading) {
        var reason = raw.slice(5).trim() || 'unknown error';
        failOta('device error: ' + reason);
      }
      return;
    }
  }

  function startOtaUpload(file) {
    if (rt.otaUploading || rt.otaAwaitingReconnect) return;
    if (!rt.clientConnected || !OH.isDeviceOnline() || !rt.subscribedTopics) {
      otaStatusText.textContent = 'Update failed: device is not online.';
      return;
    }
    if (!rt.lastState || OH.heaterIsActive()) {
      otaStatusText.textContent = 'Update failed: heater must be OFF and state must be known.';
      return;
    }
    if (!file || file.size <= 0 || file.size > OTA_MAX_FIRMWARE) {
      otaStatusText.textContent = 'Update failed: invalid firmware file size.';
      return;
    }
    stopLogStreamingByUser();
    rt.otaUploading = true;
    rt.otaAwaitingReconnect = false;
    otaReconnectWarned = false;
    otaSession = null;
    otaDeviceStatus.textContent = '';
    otaStatusText.textContent = 'Reading file...';
    otaProgressBar.style.width = '0%';
    otaProgressText.textContent = 'Reading...';
    updateAdmin();

    readFileAsArrayBuffer(file).then(function (buffer) {
      if (!rt.otaUploading) return;
      var bytes = new Uint8Array(buffer);
      if (bytes.length <= 0 || bytes.length > OTA_MAX_FIRMWARE) {
        failOta('invalid firmware file size');
        return;
      }
      var session = {
        size: bytes.length,
        bytes: bytes,
        phase: 'waitingReady',
        acknowledgedOffset: 0,
        sentOffset: 0,
        retries: 0,
        lastSendAt: 0,
        lastAckAt: Date.now(),
        startedAt: Date.now()
      };
      otaSession = session;
      setOtaProgress(0, session.size);
      otaStatusText.textContent = 'Starting update...';
      if (!OH.publishBinary(rt.subscribedTopics.ota, makeStartPacket(session.size, crc32(bytes)), function () {
        if (otaSession === session) failOta('publish failed starting update');
      })) {
        failOta('not connected');
        return;
      }
      stopOtaTicker();
      otaTicker = window.setInterval(otaTick, 25);
      updateAdmin();
    }).catch(function () {
      if (rt.otaUploading) failOta('could not read firmware file');
    });
  }

  function cancelOtaUpload() {
    if (!rt.otaUploading) return;
    if (rt.clientConnected && rt.subscribedTopics) {
      OH.publishBinary(rt.subscribedTopics.ota, new Uint8Array([0x03]));
    }
    stopOtaTicker();
    rt.otaUploading = false;
    otaSession = null;
    otaProgressText.textContent = 'Aborted';
    otaStatusText.textContent = 'Update aborted.';
    updateAdmin();
  }

  function onOtaFileSelected() {
    var f = otaFileInput.files && otaFileInput.files[0] ? otaFileInput.files[0] : null;
    otaSelectedFile = f;
    updateOtaUi();
  }

  function checkOtaReconnected() {
    if (rt.otaAwaitingReconnect && rt.clientConnected && rt.deviceStatus === 'online' &&
        OH.isHeartbeatFresh() && rt.lastStateAt !== null && rt.lastStateAt > rt.otaDoneAt) {
      rt.otaAwaitingReconnect = false;
      otaReconnectWarned = false;
      otaStatusText.textContent = 'Complete — device online (fw ' + rt.lastState.fw + ')';
      return true;
    }
    return false;
  }

  function handleDisconnectRequested() {
    if (logStreamActive) stopLogStreamingByUser();
    if (rt.otaUploading && rt.clientConnected && rt.subscribedTopics) {
      OH.publishBinary(rt.subscribedTopics.ota, new Uint8Array([0x03]));
    }
  }

  function handleConnectionLost(manual) {
    stopLogKeepAlive();
    if (logStreamActive) {
      flushLogRemainder();
      logStreamActive = false;
      setLogStatus('Stopped: disconnected', 'warn');
    }
    if (rt.otaUploading) {
      stopOtaTicker();
      rt.otaUploading = false;
      otaSession = null;
      otaProgressText.textContent = manual ? 'Aborted' : 'Failed';
      otaStatusText.textContent = manual ? 'Update aborted (disconnected).' : 'Update failed: connection lost.';
    } else if (manual && otaStatusText.textContent.indexOf('Update complete') === 0) {
      otaStatusText.textContent = 'Disconnected.';
    }
    updateAdmin();
  }

  function handlePageHide() {
    if (logStreamActive) {
      flushLogRemainder();
      if (rt.clientConnected && rt.subscribedTopics) OH.publishText(rt.subscribedTopics.logcmd, 'OFF');
      stopLogKeepAlive();
      logStreamActive = false;
    }
    if (rt.otaUploading && rt.clientConnected && rt.subscribedTopics) {
      OH.publishBinary(rt.subscribedTopics.ota, new Uint8Array([0x03]));
    }
  }

  logStartBtn.addEventListener('click', function () { startLogStream(); });
  logStopBtn.addEventListener('click', function () { stopLogStreamingByUser(); });
  logPauseBtn.addEventListener('click', function () {
    if (!logStreamActive) return;
    logPaused = !logPaused;
    if (!logPaused) consoleEl.scrollTop = consoleEl.scrollHeight;
    updateLogButtons();
  });
  logClearBtn.addEventListener('click', function () {
    clearLogOutput();
    updateLogButtons();
  });
  logCopyBtn.addEventListener('click', function () {
    var raw = exportLogText();
    if (!raw) return;
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(raw).catch(function () { /* ignore */ });
    }
  });
  logDownloadBtn.addEventListener('click', function () {
    var raw = exportLogText();
    if (!raw) return;
    var blob = new Blob([raw], { type: 'text/plain;charset=utf-8' });
    var url = URL.createObjectURL(blob);
    var a = document.createElement('a');
    a.href = url;
    a.download = 'oil-heater-log-' + OH.formatStampForFile(Date.now()) + '.txt';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    window.setTimeout(function () { URL.revokeObjectURL(url); }, 1000);
  });

  otaFileInput.addEventListener('change', onOtaFileSelected);
  otaFlashBtn.addEventListener('click', function () {
    if (otaFlashBtn.disabled || !otaSelectedFile) return;
    var name = OH.text(otaSelectedFile.name, 120);
    var msg = 'Heater must be OFF. Flash ' + name + ' (' + otaSelectedFile.size +
      ' bytes)? Device will reboot; keep this tab open.';
    if (!window.confirm(msg)) return;
    startOtaUpload(otaSelectedFile);
  });
  otaCancelBtn.addEventListener('click', cancelOtaUpload);

  simToggleBtn.addEventListener('click', function () {
    var s = rt.lastState;
    var active = !!(s && s.sim);
    publishSim({ enable: !active }, active ? 'Disable simulation' : 'Enable simulation');
  });

  [simTSun, simTCom, simTIn, simThreshold].forEach(function (el) {
    el.addEventListener('input', function () {
      simInputsEdited = true;
      simPendingApply = null;
    });
  });

  simApplyTempsBtn.addEventListener('click', function () {
    var payload = {
      t_sun: simNumInput(simTSun, 30),
      t_com: simNumInput(simTCom, 28),
      t_in: simNumInput(simTIn, 30),
      threshold: simNumInput(simThreshold, 34)
    };
    if (publishSim(payload, 'Apply temperatures')) {
      simPendingApply = payload;
      simInputsEdited = false;
    }
  });

  simBurnerBtn.addEventListener('click', function () {
    var s = rt.lastState;
    var burner = !!(s && s.burner);
    publishSim({ burner: burner ? 0 : 1 }, burner ? 'Burner OFF' : 'Burner ON');
  });

  simButtonBtn.addEventListener('click', function () {
    var s = rt.lastState;
    var button = !!(s && s.sim_button);
    publishSim({ button: button ? 0 : 1 }, button ? 'Main switch released' : 'Main switch pressed');
  });

  OH.registerView('admin', {
    onShow: updateAdmin,
    onConnectionChanged: updateAdmin,
    onDeviceChanged: updateAdmin,
    onState: function () {
      checkOtaReconnected();
      updateAdmin();
    },
    onLog: handleLogChunk,
    onOtaStatus: handleOtaStatusText,
    onMqttConnect: function () {
      if (logStreamActive) stopLogStreamLocal('Stopped: reconnected', false);
      updateAdmin();
    },
    onDisconnectRequested: handleDisconnectRequested,
    onConnectionLost: handleConnectionLost,
    onPageHide: handlePageHide,
    onTick: function () {
      updateAdmin();
      if (rt.otaAwaitingReconnect && Date.now() - rt.otaDoneAt > OTA_RECONNECT_GUIDANCE_MS && !otaReconnectWarned) {
        otaReconnectWarned = true;
        otaStatusText.textContent = 'Device has not reconnected. Wait a little longer or power-cycle; ' +
          'if it does not boot, local USB recovery is required.';
      }
      if (checkOtaReconnected()) updateAdmin();
    },
    beforeHide: function () {
      if (rt.otaUploading) {
        if (!window.confirm('A firmware update is in progress. Leaving this page will abort the upload. Leave anyway?')) {
          return false;
        }
        cancelOtaUpload();
      }
      return true;
    },
    onHide: function () {
      if (logStreamActive) stopLogStreamingByUser();
    }
  });

  updateAdmin();
})();
