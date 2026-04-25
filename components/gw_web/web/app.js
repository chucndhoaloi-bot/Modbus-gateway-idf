// ── Tab switching ──
function showTab(name) {
    document.querySelectorAll('.tab').forEach(function(t){ t.classList.remove('active'); });
    document.querySelectorAll('nav button').forEach(function(b){ b.classList.remove('active'); });
    document.getElementById('tab-' + name).classList.add('active');
    document.getElementById('btn-' + name).classList.add('active');
    if (name === 'status') loadStatus();
    if (name === 'config') loadConfig();
    if (name === 'stats')  loadStats();
    if (name === 'diag')   { loadSlaves(); loadErrors(); }
    if (name === 'ota')    pollOta();
}

async function apiGet(url) {
    var resp = await fetch(url);
    if (!resp.ok) throw new Error('HTTP ' + resp.status);
    return resp.json();
}
async function apiPost(url, body) {
    var resp = await fetch(url, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: body ? JSON.stringify(body) : ''
    });
    if (!resp.ok) throw new Error('HTTP ' + resp.status);
    return resp.json();
}

function fmtUptime(s) {
    var d = Math.floor(s / 86400),
        h = Math.floor((s % 86400) / 3600),
        m = Math.floor((s % 3600) / 60),
        sec = s % 60;
    var parts = [];
    if (d) parts.push(d + 'd');
    if (h) parts.push(h + 'h');
    if (m) parts.push(m + 'm');
    parts.push(sec + 's');
    return parts.join(' ');
}

async function loadStatus() {
    var el = document.getElementById('status-content');
    try {
        var s = await apiGet('/api/status');
        el.innerHTML =
            '<table>' +
            '<tr><th>Uptime</th><td>'      + fmtUptime(s.uptime_s) + '</td></tr>' +
            '<tr><th>Free Heap</th><td>'   + s.free_heap + ' B</td></tr>' +
            '<tr><th>Min Heap</th><td>'    + s.min_heap  + ' B</td></tr>' +
            '<tr><th>Ethernet Link</th><td>' + (s.eth_link ? 'UP' : 'DOWN') + '</td></tr>' +
            '<tr><th>IP</th><td>'          + s.eth_ip + '</td></tr>' +
            '<tr><th>TCP Port</th><td>'    + s.tcp_port + '</td></tr>' +
            '<tr><th>UDP</th><td>'         + (s.udp_enabled ? 'on (port ' + s.udp_port + ')' : 'off') + '</td></tr>' +
            '<tr><th>Active Clients</th><td>' + s.active_clients + '</td></tr>' +
            '<tr><th>Requests</th><td>'    + s.requests_total + '</td></tr>' +
            '<tr><th>Successful</th><td>'  + s.responses_ok + '</td></tr>' +
            '</table>';
    } catch (e) {
        el.innerHTML = '<p class="msg-err">Error: ' + e.message + '</p>';
    }
}

async function loadConfig() {
    try {
        var c = await apiGet('/api/config');
        document.getElementById('cfg-dhcp').checked       = c.dhcp_enabled;
        document.getElementById('cfg-ip').value           = c.ip;
        document.getElementById('cfg-mask').value         = c.mask;
        document.getElementById('cfg-gw').value           = c.gw;
        document.getElementById('cfg-tcp-port').value     = c.tcp_port;
        document.getElementById('cfg-baud').value         = c.baud;
        document.getElementById('cfg-parity').value       = c.parity;
        document.getElementById('cfg-stop').value         = c.stop_bits;
        document.getElementById('cfg-rtu-timeout').value  = c.rtu_timeout_ms;
        document.getElementById('cfg-retries').value      = c.max_retries;
        document.getElementById('cfg-udp-en').checked     = c.udp_enabled;
        document.getElementById('cfg-udp-port').value     = c.udp_port;
        document.getElementById('cfg-byte-timeout').value = c.byte_timeout_ms;
        document.getElementById('cfg-retry-delay').value  = c.retry_delay_ms;
        document.getElementById('cfg-frame-delay').value  = c.frame_delay_ms;
        document.getElementById('cfg-max-clients').value  = c.max_clients;
        document.getElementById('cfg-queue-depth').value  = c.queue_depth;
        document.getElementById('cfg-auth-en').checked    = c.auth_enabled;
        document.getElementById('cfg-auth-user').value    = c.auth_user;
        document.getElementById('cfg-wdt').value          = c.wdt_timeout_s;
    } catch (e) { showCfgMsg('Error: ' + e.message, false); }
}

async function saveConfig(ev) {
    ev.preventDefault();
    var body = {
        dhcp_enabled:    document.getElementById('cfg-dhcp').checked,
        ip:              document.getElementById('cfg-ip').value,
        mask:            document.getElementById('cfg-mask').value,
        gw:              document.getElementById('cfg-gw').value,
        tcp_port:        +document.getElementById('cfg-tcp-port').value,
        baud:            +document.getElementById('cfg-baud').value,
        parity:          +document.getElementById('cfg-parity').value,
        stop_bits:       +document.getElementById('cfg-stop').value,
        rtu_timeout_ms:  +document.getElementById('cfg-rtu-timeout').value,
        max_retries:     +document.getElementById('cfg-retries').value,
        udp_enabled:     document.getElementById('cfg-udp-en').checked,
        udp_port:        +document.getElementById('cfg-udp-port').value,
        byte_timeout_ms: +document.getElementById('cfg-byte-timeout').value,
        retry_delay_ms:  +document.getElementById('cfg-retry-delay').value,
        frame_delay_ms:  +document.getElementById('cfg-frame-delay').value,
        max_clients:     +document.getElementById('cfg-max-clients').value,
        queue_depth:     +document.getElementById('cfg-queue-depth').value,
        auth_enabled:    document.getElementById('cfg-auth-en').checked,
        auth_user:       document.getElementById('cfg-auth-user').value,
        // Phase B.3 — auth_pass intentionally NOT submitted here. The
        // server rejects setting auth_pass via /api/config; the only
        // path is POST /api/config/password (validates strength).
        wdt_timeout_s:   +document.getElementById('cfg-wdt').value
    };
    try {
        var r = await apiPost('/api/config', body);
        showCfgMsg(r.message || (r.ok ? 'Saved' : 'Error'), r.ok);
    } catch (e) { showCfgMsg('Error: ' + e.message, false); }
}

function showCfgMsg(m, ok) {
    var el = document.getElementById('config-message');
    el.textContent = m; el.className = ok ? 'msg-ok' : 'msg-err';
}

async function rebootDevice() {
    if (!confirm('Reboot gateway?')) return;
    try {
        await apiPost('/api/reboot');
        showCfgMsg('Rebooting — page reloads in 5 s', true);
        setTimeout(function(){ location.reload(); }, 5000);
    } catch (e) { showCfgMsg('Error: ' + e.message, false); }
}

async function loadStats() {
    var el = document.getElementById('stats-content');
    try {
        var s = await apiGet('/api/stats');
        var rows = '';
        for (var k in s) {
            rows += '<tr><th>' + k + '</th><td>' + s[k] + '</td></tr>';
        }
        el.innerHTML = '<table>' + rows + '</table>';
    } catch (e) {
        el.innerHTML = '<p class="msg-err">Error: ' + e.message + '</p>';
    }
}

async function resetStats() {
    if (!confirm('Reset all counters?')) return;
    try { await apiPost('/api/stats/reset'); loadStats(); }
    catch (e) { alert('Error: ' + e.message); }
}

async function loadSlaves() {
    var el = document.getElementById('diag-slaves');
    try {
        var data = await apiGet('/api/diag/slaves');
        if (data.length === 0) { el.innerHTML = '<p>No slaves seen yet.</p>'; return; }
        var html = '<table><tr><th>Addr</th><th>Status</th><th>Req</th><th>OK</th>'
                 + '<th>Timeout</th><th>CRC</th><th>Exc</th></tr>';
        data.forEach(function(s){
            var st = s.online ? '<span class="online">ONLINE</span>'
                              : '<span class="offline">OFFLINE</span>';
            html += '<tr><td>' + s.address + '</td><td>' + st + '</td>'
                  + '<td>' + s.requests + '</td><td>' + s.ok + '</td>'
                  + '<td>' + s.timeouts + '</td><td>' + s.crc_errors + '</td>'
                  + '<td>' + s.exceptions + '</td></tr>';
        });
        html += '</table>';
        el.innerHTML = html;
    } catch (e) { el.innerHTML = '<p class="msg-err">Error: ' + e.message + '</p>'; }
}

async function loadErrors() {
    var el = document.getElementById('diag-errors');
    try {
        var data = await apiGet('/api/diag/errors');
        if (data.length === 0) { el.innerHTML = '<p>No errors logged.</p>'; return; }
        var html = '<table><tr><th>Time (ms)</th><th>Slave</th><th>FC</th><th>Type</th><th>Exc</th><th>TxID</th></tr>';
        data.forEach(function(e){
            html += '<tr><td>' + e.ts_ms + '</td><td>' + e.slave + '</td>'
                  + '<td>0x' + e.fc.toString(16) + '</td>'
                  + '<td>' + e.type + '</td>'
                  + '<td>0x' + e.exception.toString(16) + '</td>'
                  + '<td>0x' + e.transaction_id.toString(16) + '</td></tr>';
        });
        html += '</table>';
        el.innerHTML = html;
    } catch (e) { el.innerHTML = '<p class="msg-err">Error: ' + e.message + '</p>'; }
}

// ── OTA ──
async function startOta() {
    var f = document.getElementById('ota-file').files[0];
    if (!f) { alert('Pick a .bin file first'); return; }
    var msg = document.getElementById('ota-message');
    var bar = document.getElementById('ota-progress');
    msg.textContent = 'Uploading ' + f.name + ' (' + f.size + ' B)...';
    msg.className = '';
    bar.value = 0;

    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/ota');
    xhr.upload.onprogress = function(ev) {
        if (ev.lengthComputable) bar.value = (ev.loaded / ev.total) * 100;
    };
    xhr.onload = function() {
        if (xhr.status >= 200 && xhr.status < 300) {
            msg.textContent = 'OTA OK — device rebooting.';
            msg.className = 'msg-ok';
            bar.value = 100;
            setTimeout(function(){ location.reload(); }, 5000);
        } else {
            msg.textContent = 'OTA failed: HTTP ' + xhr.status + ' ' + xhr.responseText;
            msg.className = 'msg-err';
        }
    };
    xhr.onerror = function() {
        msg.textContent = 'OTA upload network error';
        msg.className = 'msg-err';
    };
    xhr.send(f);
}

async function pollOta() {
    try {
        var s = await apiGet('/api/ota/status');
        var msg = document.getElementById('ota-message');
        if (s.state === 'in_progress') {
            msg.textContent = 'OTA progress: ' + s.progress_pct + '%';
            document.getElementById('ota-progress').value = s.progress_pct;
        }
    } catch (e) { /* ignore */ }
}

// ── Phase B.3 — lock-overlay (force change password on first boot) ──
async function checkLock() {
    try {
        var s = await apiGet('/api/status');
        var ov = document.getElementById('lock-overlay');
        if (s.must_change_password) {
            ov.style.display = 'flex';
            return true;
        }
        ov.style.display = 'none';
    } catch (e) { /* ignore — page reload will retry */ }
    return false;
}

async function submitNewPassword(ev) {
    ev.preventDefault();
    var p1  = document.getElementById('new-pass-1').value;
    var p2  = document.getElementById('new-pass-2').value;
    var err = document.getElementById('lock-error');
    err.textContent = '';

    if (p1 !== p2)        { err.textContent = 'Passwords do not match.'; return; }
    if (p1.length < 8)    { err.textContent = 'Need ≥ 8 characters.';    return; }

    try {
        // Same-origin fetch — browser auto-attaches the cached
        // HTTP Basic Auth header obtained from the earlier
        // checkLock() -> /api/status request. The server still
        // requires gw_auth_check() to pass before unlocking.
        var resp = await fetch('/api/config/password', {
            method:      'POST',
            credentials: 'same-origin',
            headers:     { 'Content-Type': 'application/json' },
            body:        JSON.stringify({ new_pass: p1 }),
        });
        if (!resp.ok) {
            var body = await resp.text();
            err.textContent = 'Server rejected: ' + body;
            return;
        }
        document.getElementById('lock-overlay').style.display = 'none';
        alert('Password updated. Please log in again with the new password.');
        location.reload();
    } catch (e) {
        err.textContent = 'Network error: ' + e;
    }
}

// Run lock check before doing anything else.
document.addEventListener('DOMContentLoaded', checkLock);
