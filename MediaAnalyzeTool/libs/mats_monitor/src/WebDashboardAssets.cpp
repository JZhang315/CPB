// Embedded single-page application of the MATS Monitor web dashboard (no external libraries, no internet).
// Each asset is split into raw string chunks well below MSVC's ~16 KB limit per string literal (C2026);
// WebDashboard::assetChunkSizes() lets a unit test enforce that.
#include <string>
#include <vector>

#include "mats/monitor/WebDashboard.h"

namespace mats {
namespace monitor {

namespace {

const char* const kIndexHtml[] = {R"MATS(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>MATS Monitor</title>
<link rel="stylesheet" href="/app.css">
</head><body>
<header class="top">
  <a class="brand" href="#/Dashboard"><span class="logo">MATS</span><span class="logo2">Monitor</span><span class="site" id="site"></span></a>
  <span class="health grey" id="health" title="overall health">&#8226;</span>
  <nav><ul>
    <li><a href="#/Dashboard" data-page="Dashboard">Home</a></li>
    <li><a href="#/Services" data-page="Services">Services</a></li>
    <li class="dropdown"><a href="javascript:void(0)" data-page="-" data-group="Thumbs,Videoquality,Loudness,Etr290">Overviews &#9662;</a>
      <ul class="menu">
        <li><a href="#/Thumbs">Thumbs</a></li>
        <li><a href="#/Videoquality">Video quality</a></li>
        <li><a href="#/Loudness">Loudness</a></li>
        <li><a href="#/Etr290">ETR 290</a></li>
      </ul></li>
    <li class="dropdown"><a href="javascript:void(0)" data-page="-" data-group="Setup,Alarms">Setup &#9662;</a>
      <ul class="menu">
        <li><a href="#/Setup">Configuration</a></li>
        <li><a href="#/Alarms">Alarm log</a></li>
      </ul></li>
    <li class="dropdown"><a href="javascript:void(0)" data-page="-" data-group="Help">Help &#9662;</a>
      <ul class="menu">
        <li><a href="#/Help">About / API</a></li>
        <li><a href="/metrics" target="_blank">Prometheus metrics</a></li>
      </ul></li>
  </ul></nav>
</header>
<main id="app" class="app"><div class="empty">Loading&#8230;</div></main>
<footer class="foot"><span>MATS Monitor &#8212; MediaAnalyzeTool</span><span id="conn" class="conn">connecting&#8230;</span><span id="clock"></span></footer>
<script src="/app.js"></script>
</body></html>
)MATS"};

const char* const kCss[] = {R"MATS(*{box-sizing:border-box}
html,body{margin:0;height:100%}
body{font-family:"Segoe UI",Roboto,Helvetica,Arial,sans-serif;font-size:14px;background:#eef1f5;color:#1d2430;display:flex;flex-direction:column}
a{color:#0b6e99;text-decoration:none}
.top{display:flex;align-items:center;background:#18202b;color:#fff;padding:0 18px;height:58px;box-shadow:0 2px 4px rgba(0,0,0,.25);position:relative;z-index:10}
.brand{display:flex;align-items:baseline;gap:6px;color:#fff;font-size:24px}
.logo{font-weight:800;letter-spacing:1px;color:#3fc1c9}.logo2{font-weight:300}
.site{font-size:18px;color:#c9d3df;margin-left:6px}.site:before{content:"/ ";color:#6b7a8c}
.health{margin-left:14px;width:16px;height:16px;border-radius:50%;display:inline-block;font-size:0;border:2px solid #0006}
.health.green{background:#2fb05a}.health.yellow{background:#f0b429}.health.red{background:#e5484d;animation:blink 1s infinite}.health.grey{background:#8a95a3}
@keyframes blink{50%{opacity:.4}}
nav{margin-left:auto}nav>ul{list-style:none;margin:0;padding:0;display:flex;gap:4px}
nav li{position:relative}
nav a{display:block;color:#e8edf3;padding:8px 16px;border-radius:4px;font-weight:600}
nav a:hover{background:#2a3644}nav a.active{background:#0f8b94;color:#fff}
.menu{display:none;position:absolute;right:0;top:100%;background:#fff;list-style:none;margin:4px 0 0;padding:4px 0;min-width:180px;border-radius:4px;box-shadow:0 6px 18px rgba(0,0,0,.25)}
.menu a{color:#1d2430;font-weight:400;border-radius:0}.menu a:hover{background:#e7f4f5}
.dropdown.open .menu{display:block}
.app{flex:1;padding:16px 20px;overflow:auto}
.foot{display:flex;gap:20px;justify-content:space-between;background:#18202b;color:#9fb0c2;padding:6px 18px;font-size:12px}
.conn.ok{color:#5fd48a}.conn.bad{color:#ff7b7b}
.empty,.muted{color:#7a8591;font-style:italic;padding:8px}
h2.section{font-size:15px;margin:18px 0 8px;color:#38475a}
.center{text-align:center}
.cards{display:grid;grid-template-columns:repeat(auto-fill,minmax(300px,1fr));gap:14px}
.card{background:#fff;border-radius:6px;box-shadow:0 1px 3px rgba(0,0,0,.15);overflow:hidden;display:flex;flex-direction:column}
.card-h{color:#fff;font-weight:700;font-size:16px;padding:8px 12px;display:flex;justify-content:space-between;align-items:center}
.card.st-ok .card-h{background:#2e9e4f}.card.st-warning .card-h{background:#e0a020}.card.st-alarm .card-h{background:#d63c3c}.card.st-unknown .card-h{background:#7a8591}
.card .cnt{background:#0004;border-radius:10px;padding:0 8px;font-size:12px}
.svcs{list-style:none;margin:0;padding:4px 0;max-height:230px;overflow-y:auto}
.svc a{display:flex;align-items:center;gap:8px;padding:4px 12px;color:#1d2430;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.svc a:hover{background:#f0f5fa}
.svc.st-warning a{color:#a66b00}.svc.st-alarm a{color:#c62828;font-weight:600}
.ico{width:18px;height:14px;flex:none}.svc.st-ok .ico{fill:#2e9e4f}.svc.st-warning .ico{fill:#e0a020}.svc.st-alarm .ico{fill:#d63c3c}
.toolbar{display:flex;align-items:center;gap:10px;margin:4px 0 10px;flex-wrap:wrap}
.toolbar input[type=search],.toolbar select,.toolbar input[type=password],.toolbar input[type=text]{padding:5px 8px;border:1px solid #c5ced8;border-radius:4px;background:#fff}
.toolbar .sp{flex:1}
button{padding:5px 12px;border:1px solid #0f8b94;background:#0f8b94;color:#fff;border-radius:4px;cursor:pointer}
button:disabled{opacity:.4;cursor:default}button.ghost{background:#fff;color:#0f8b94}
table.grid{width:100%;border-collapse:collapse;background:#fff;box-shadow:0 1px 3px rgba(0,0,0,.12);font-size:13px}
.grid th{background:#e3e8ee;text-align:left;padding:6px 8px;cursor:pointer;user-select:none;white-space:nowrap}
.grid th.sorted:after{content:" \25BE"}.grid th.sorted.asc:after{content:" \25B4"}
.grid td{padding:5px 8px;border-top:1px solid #edf0f3;vertical-align:top}
.grid tr:hover td{background:#f6f9fc}
.grid tr.active td:first-child{border-left:3px solid #d63c3c}
.chip{display:inline-block;min-width:64px;text-align:center;padding:1px 8px;border-radius:3px;color:#fff;font-weight:600;font-size:12px}
.chip-QoS{background:#8e44ad}.chip-ETR290{background:#1565c0}.chip-Video{background:#00897b}.chip-Audio{background:#ef6c00}.chip-SI{background:#5d6d7e}.chip-System{background:#6d4c41}
.sev-critical,.sev-error{color:#c62828;font-weight:600}.sev-warning{color:#a66b00}.sev-info{color:#3b6ea5}
.badge{display:inline-block;padding:0 6px;border-radius:3px;background:#d63c3c;color:#fff;font-size:11px}
.pager{margin-left:auto;display:flex;align-items:center;gap:6px}
.thumbs{display:grid;gap:8px}
.thumb{background:#000;border-radius:4px;overflow:hidden;position:relative;cursor:pointer;border:3px solid transparent}
.thumb.st-warning{border-color:#e0a020}.thumb.st-alarm{border-color:#d63c3c}
.thumb img{width:100%;aspect-ratio:16/9;object-fit:cover;display:block;background:#222}
.thumb .noimg{aspect-ratio:16/9;display:flex;align-items:center;justify-content:center;color:#888}
.thumb .cap{position:absolute;left:0;right:0;bottom:0;background:#000a;color:#fff;font-size:12px;padding:2px 6px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.panel{background:#fff;border-radius:6px;box-shadow:0 1px 3px rgba(0,0,0,.15);padding:10px 14px;margin-bottom:14px}
.ptitle{font-weight:600;color:#38475a;margin-bottom:6px;text-align:center}
.chart{position:relative;width:100%;min-height:270px}
.chart svg{display:block;width:100%}
.chart .axis{font-size:10px;fill:#6b7a8c}.chart .gridl{stroke:#e5e9ee}
.tip{position:absolute;pointer-events:none;background:#fff;border:1px solid #9fb0c2;border-radius:4px;padding:4px 8px;font-size:12px;box-shadow:0 2px 6px rgba(0,0,0,.2);white-space:nowrap;display:none}
.legend{display:flex;gap:16px;justify-content:center;font-size:12px}.legend i{display:inline-block;width:14px;height:3px;margin-right:4px;vertical-align:middle}
.vqrow{display:grid;grid-template-columns:2fr 1fr;gap:14px}
.gwrap{display:flex;justify-content:space-around;flex-wrap:wrap}
.gauge{text-align:center;font-size:12px}.gauge .gt{font-weight:600;font-size:14px}.gauge .mm{color:#6b7a8c}
#vimg{width:100%;border-radius:4px;background:#222;min-height:120px}
td.ok{background:#dff3e4}td.bad{background:#fbe0e0;color:#a31515;font-weight:600}
.etr{display:grid;grid-template-columns:repeat(auto-fill,minmax(520px,1fr));gap:14px}
.etrcols{display:grid;grid-template-columns:repeat(3,1fr);gap:8px}
.etrcols h4{margin:4px 0;font-size:13px;display:flex;align-items:center;gap:6px}
.chk{display:flex;align-items:center;gap:6px;font-size:12px;padding:2px 0}.chk .n{flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.chk .c{color:#6b7a8c;min-width:30px;text-align:right}
.led{width:11px;height:11px;border-radius:50%;display:inline-block;flex:none;box-shadow:inset 0 -1px 2px #0005}
.led.green{background:#2fb05a}.led.amber{background:#f0b429}.led.red{background:#e5484d}.led.grey{background:#aab4bf}
.kv{border-collapse:collapse}.kv td{padding:3px 10px 3px 0;vertical-align:top}.kv td:first-child{color:#6b7a8c}
textarea.cfg{width:100%;min-height:340px;font-family:Consolas,monospace;font-size:12px;border:1px solid #c5ced8;border-radius:4px;padding:8px}
.msg.ok{color:#2e7d32}.msg.bad{color:#c62828}
@media (max-width:900px){.vqrow{grid-template-columns:1fr}.etrcols{grid-template-columns:1fr}nav a{padding:8px 8px}.site{display:none}}
)MATS"};

const char* const kJs[] = {
    // ---------------------------------------------------------------- core, router, header
    R"MATS('use strict';
(function () {
var S = { poll: 1500, timer: null, page: '', arg: '', refresh: null, statusFails: 0 };
var CATS = ['QoS', 'ETR290', 'Video', 'Audio', 'SI', 'System'];
function $(s, r) { return (r || document).querySelector(s); }
function $$(s, r) { return Array.prototype.slice.call((r || document).querySelectorAll(s)); }
function esc(v) {
  return String(v === undefined || v === null ? '' : v).replace(/[&<>"']/g, function (c) {
    return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
  });
}
function api(p) {
  return fetch(p, { cache: 'no-store' }).then(function (r) {
    if (!r.ok) throw new Error(r.status + ' ' + p);
    return r.json();
  });
}
function fail(e) { if (window.console) console.warn(e); }
function rate(b) { if (!b) return '-'; return b >= 1e6 ? (b / 1e6).toFixed(2) + ' Mbps' : (b / 1e3).toFixed(0) + ' kbps'; }
function num(v, d) { return (typeof v === 'number' && isFinite(v)) ? v.toFixed(d === undefined ? 1 : d) : '-'; }
function pad(n, w) { n = String(n < 0 ? '' : n); while (n.length < w) n = '0' + n; return n; }
function hms(ms) { var d = new Date(ms); return pad(d.getHours(), 2) + ':' + pad(d.getMinutes(), 2) + ':' + pad(d.getSeconds(), 2); }
function enc(k) { return encodeURIComponent(k); }
var ICON_TV = '<svg class="ico" viewBox="0 0 18 14"><rect x="1" y="1" width="16" height="10" rx="1.5"/><rect x="6" y="12" width="6" height="2"/></svg>';
var ICON_RADIO = '<svg class="ico" viewBox="0 0 18 14"><path d="M2 5h4l5-4v12l-5-4H2z"/><path d="M13 4q3 3 0 6" stroke="#888" fill="none" stroke-width="1.5"/></svg>';
var ICON_DATA = '<svg class="ico" viewBox="0 0 18 14"><rect x="2" y="2" width="14" height="3"/><rect x="2" y="7" width="14" height="3"/></svg>';
function icon(t) { return t === 'radio' ? ICON_RADIO : (t === 'data' ? ICON_DATA : ICON_TV); }

var PAGES = {};
function closeMenus() { $$('.dropdown.open').forEach(function (d) { d.classList.remove('open'); }); }
function route() {
  var h = (location.hash || '#/Dashboard').replace(/^#\/?/, '');
  var parts = h.split('/');
  var name = parts[0] || 'Dashboard';
  if (!PAGES[name]) name = 'Dashboard';
  S.page = name;
  S.arg = decodeURIComponent(parts.slice(1).join('/'));
  $$('nav a[data-page]').forEach(function (a) {
    var g = a.getAttribute('data-group');
    a.classList.toggle('active', a.getAttribute('data-page') === name || (g && g.split(',').indexOf(name) >= 0));
  });
  closeMenus();
  S.refresh = null;
  var app = $('#app');
  app.innerHTML = '';
  PAGES[name](app, S.arg);
  tick();
}
function tick() { if (S.refresh) S.refresh(); }
function restartTimer() {
  if (S.timer) clearInterval(S.timer);
  S.timer = setInterval(function () { tick(); loadStatus(); }, S.poll);
}
function loadStatus() {
  api('/api/status').then(function (s) {
    S.statusFails = 0;
    $('#site').textContent = s.site || '';
    document.title = 'MATS Monitor' + (s.site ? ' / ' + s.site : '');
    var h = $('#health');
    h.className = 'health ' + (s.health || 'grey');
    h.title = 'overall health: ' + (s.health || 'unknown') + (s.alarms ? ', ' + s.alarms.activeCount + ' active alarms' : '');
    var c = $('#conn'); c.className = 'conn ok'; c.textContent = 'online';
    $('#clock').textContent = new Date(s.serverTimeMs || Date.now()).toLocaleString();
    if (s.pollIntervalMs && s.pollIntervalMs >= 500 && s.pollIntervalMs !== S.poll) { S.poll = s.pollIntervalMs; restartTimer(); }
  }).catch(function () {
    S.statusFails++;
    var c = $('#conn'); c.className = 'conn bad'; c.textContent = 'offline (retrying)';
    $('#health').className = 'health grey';
  });
}
document.addEventListener('click', function (e) {
  var dd = e.target.closest ? e.target.closest('.dropdown') : null;
  var opener = dd && e.target.closest('a') && e.target.closest('a').parentNode === dd;
  $$('.dropdown.open').forEach(function (d) { if (d !== dd) d.classList.remove('open'); });
  if (opener) { dd.classList.toggle('open'); e.preventDefault(); }
});
window.addEventListener('hashchange', route);
window.addEventListener('load', function () { loadStatus(); route(); restartTimer(); });

// ---------------------------------------------------------------- Dashboard
PAGES.Dashboard = function (app) {
  app.innerHTML = '<div class="cards" id="cards"></div><h2 class="section">Alarm log</h2><div id="alog"></div>';
  var log = alarmLog($('#alog', app), { pageSize: 15 });
  S.refresh = function () {
    api('/api/inputs').then(function (list) {
      var box = $('#cards');
      if (!box) return;
      var scroll = {};
      $$('.card', box).forEach(function (c) { scroll[c.getAttribute('data-id')] = $('.svcs', c).scrollTop; });
      box.innerHTML = list.length ? list.map(cardHtml).join('') : '<div class="empty">No inputs yet &#8212; waiting for data.</div>';
      $$('.card', box).forEach(function (c) { var s = scroll[c.getAttribute('data-id')]; if (s) $('.svcs', c).scrollTop = s; });
    }).catch(fail);
    log.load();
  };
};
function cardHtml(i) {
  var svcs = i.services.map(function (s) {
    var label = (s.serviceId >= 0 ? 'Program ' + pad(s.serviceId, 5) + ' - ' : '') + s.name;
    return '<li class="svc st-' + esc(s.state) + '"><a href="#/Videoquality/' + enc(s.key) + '" title="' + esc(s.state) + '">' +
      icon(s.type) + '<span>' + esc(label) + '</span></a></li>';
  }).join('');
  return '<div class="card st-' + esc(i.state) + '" data-id="' + esc(i.id) + '"><div class="card-h" title="' + esc(i.id) + '"><span>' +
    esc(i.title) + '</span>' + (i.activeAlarms ? '<span class="cnt">' + i.activeAlarms + ' alarm' + (i.activeAlarms > 1 ? 's' : '') + '</span>' : '') +
    '</div><ul class="svcs">' + (svcs || '<li class="muted">no services</li>') + '</ul></div>';
}
)MATS",
    // ---------------------------------------------------------------- alarm log component, services, thumbs
    R"MATS(
var COLS = [['dateMs', 'Date'], ['input', 'Input'], ['service', 'Service'], ['pidType', 'PID / type'], ['category', 'Category'],
            ['alarm', 'Alarm'], ['details', 'Threshold / details'], ['endMs', 'End time']];
function alarmLog(root, o) {
  var st = { sort: 'dateMs', dir: -1, filter: '', cat: '', activeOnly: false, page: 0, size: o.pageSize || 20, rows: [] };
  root.innerHTML = '<div class="toolbar"><input type="search" class="f" placeholder="Filter alarms&#8230;"> <select class="c"><option value="">All categories</option>' +
    CATS.map(function (c) { return '<option>' + c + '</option>'; }).join('') +
    '</select> <label><input type="checkbox" class="a"> active only</label><span class="pager"></span></div>' +
    '<table class="grid"><thead><tr>' + COLS.map(function (c) { return '<th data-k="' + c[0] + '">' + c[1] + '</th>'; }).join('') +
    '</tr></thead><tbody></tbody></table>';
  $('.f', root).addEventListener('input', function (e) { st.filter = e.target.value.toLowerCase(); st.page = 0; render(); });
  $('.c', root).addEventListener('change', function (e) { st.cat = e.target.value; st.page = 0; render(); });
  $('.a', root).addEventListener('change', function (e) { st.activeOnly = e.target.checked; st.page = 0; render(); });
  $$('th', root).forEach(function (th) {
    th.addEventListener('click', function () {
      var k = th.getAttribute('data-k');
      if (st.sort === k) st.dir = -st.dir; else { st.sort = k; st.dir = (k === 'dateMs' || k === 'endMs') ? -1 : 1; }
      render();
    });
  });
  root.addEventListener('click', function (e) {
    var b = e.target.closest ? e.target.closest('button[data-pg]') : null;
    if (!b) return;
    st.page += parseInt(b.getAttribute('data-pg'), 10);
    render();
  });
  function render() {
    var rows = st.rows.filter(function (r) {
      if (st.cat && r.category !== st.cat) return false;
      if (st.activeOnly && !r.active) return false;
      if (!st.filter) return true;
      return [r.date, r.input, r.service, r.pidType, r.category, r.alarm, r.details, r.end].join(' ').toLowerCase().indexOf(st.filter) >= 0;
    });
    rows.sort(function (a, b) {
      var x = a[st.sort], y = b[st.sort];
      if (st.sort === 'endMs') { x = a.active ? 9e15 : x; y = b.active ? 9e15 : y; }
      if (typeof x === 'string') return x.localeCompare(y) * st.dir;
      return ((x || 0) - (y || 0)) * st.dir;
    });
    var pages = Math.max(1, Math.ceil(rows.length / st.size));
    st.page = Math.max(0, Math.min(st.page, pages - 1));
    var view = rows.slice(st.page * st.size, (st.page + 1) * st.size);
    $$('th', root).forEach(function (th) {
      var on = th.getAttribute('data-k') === st.sort;
      th.className = on ? 'sorted' + (st.dir > 0 ? ' asc' : '') : '';
    });
    $('tbody', root).innerHTML = view.length ? view.map(function (r) {
      return '<tr class="' + (r.active ? 'active' : '') + '"><td>' + esc(r.date) + '</td><td>' + esc(r.input) + '</td><td>' + esc(r.service) +
        '</td><td>' + esc(r.pidType) + '</td><td><span class="chip chip-' + esc(r.category) + '">' + esc(r.category) + '</span></td><td class="sev-' +
        esc(r.severity) + '">' + esc(r.alarm) + '</td><td>' + esc(r.details) + (r.count > 1 ? ' <span class="muted">(x' + r.count + ')</span>' : '') +
        '</td><td>' + (r.active ? '<span class="badge">active</span>' : esc(r.end)) + '</td></tr>';
    }).join('') : '<tr><td colspan="8" class="muted">No alarms.</td></tr>';
    var from = rows.length ? st.page * st.size + 1 : 0;
    $('.pager', root).innerHTML = '<span>' + from + '&#8211;' + Math.min(rows.length, (st.page + 1) * st.size) + ' of ' + rows.length +
      '</span><button class="ghost" data-pg="-1"' + (st.page <= 0 ? ' disabled' : '') + '>&#9664;</button><button class="ghost" data-pg="1"' +
      (st.page >= pages - 1 ? ' disabled' : '') + '>&#9654;</button>';
  }
  return { load: function () { api('/api/alarms?limit=' + (o.limit || 2000)).then(function (r) { st.rows = r; render(); }).catch(fail); } };
}
PAGES.Alarms = function (app) {
  app.innerHTML = '<h2 class="section">Alarm log</h2><div id="alog"></div>';
  var log = alarmLog($('#alog', app), { pageSize: 30 });
  S.refresh = function () { log.load(); };
};

PAGES.Services = function (app) {
  app.innerHTML = '<div class="toolbar"><input type="search" id="q" placeholder="Search services&#8230;"></div><table class="grid"><thead><tr>' +
    '<th>Input</th><th>Program</th><th>Name</th><th>Type</th><th>State</th><th>PIDs</th><th>Video</th><th>Bitrate</th><th></th></tr></thead><tbody id="sv"></tbody></table>';
  var q = '';
  $('#q', app).addEventListener('input', function (e) { q = e.target.value.toLowerCase(); S.refresh(); });
  S.refresh = function () {
    api('/api/services').then(function (list) {
      var tb = $('#sv');
      if (!tb) return;
      list = list.filter(function (s) { return !q || (s.name + ' ' + s.input + ' ' + s.serviceId).toLowerCase().indexOf(q) >= 0; });
      tb.innerHTML = list.length ? list.map(function (s) {
        return '<tr><td>' + esc(s.input) + '</td><td>' + (s.serviceId >= 0 ? pad(s.serviceId, 5) : '-') + '</td><td>' + icon(s.type) + ' ' + esc(s.name) +
          '</td><td>' + esc(s.type) + '</td><td class="sev-' + (s.state === 'alarm' ? 'error' : s.state === 'warning' ? 'warning' : 'info') + '">' + esc(s.state) +
          '</td><td>' + s.pids.map(function (p) { return esc(p.pid + ' ' + p.type); }).join('<br>') + '</td><td>' +
          (s.width ? s.width + 'x' + s.height + ' ' : '') + esc(s.videoCodec) + '</td><td>' + rate(s.bitrateBps) +
          '</td><td><a href="#/Videoquality/' + enc(s.key) + '">quality</a></td></tr>';
      }).join('') : '<tr><td colspan="9" class="muted">No services.</td></tr>';
    }).catch(fail);
  };
};

PAGES.Thumbs = function (app) {
  var grid = parseInt(localStorage.getItem('matsGrid') || '4', 10);
  app.innerHTML = '<div class="toolbar">Grid <input type="range" min="1" max="8" id="grid" value="' + grid + '"> <span id="gv">' + grid +
    '</span><span class="sp"></span>Search <input type="search" id="q"></div><div class="thumbs" id="th"></div>';
  var box = $('#th', app), tiles = {}, q = '';
  function cols() { box.style.gridTemplateColumns = 'repeat(' + grid + ', 1fr)'; $('#gv').textContent = grid; }
  cols();
  $('#grid', app).addEventListener('input', function (e) { grid = parseInt(e.target.value, 10); localStorage.setItem('matsGrid', grid); cols(); });
  $('#q', app).addEventListener('input', function (e) { q = e.target.value.toLowerCase(); S.refresh(); });
  S.refresh = function () {
    api('/api/services').then(function (list) {
      var seen = {};
      var msg = $('.empty', box);
      if (msg && list.length) box.removeChild(msg);
      list.forEach(function (s) {
        if (q && (s.name + ' ' + s.input).toLowerCase().indexOf(q) < 0) return;
        seen[s.key] = true;
        var t = tiles[s.key];
        if (!t) {
          t = document.createElement('div');
          t.innerHTML = '<div class="noimg">no picture</div><div class="cap"></div>';
          t.addEventListener('click', function () { location.hash = '#/Videoquality/' + enc(s.key); });
          tiles[s.key] = t;
        }
        t.className = 'thumb st-' + s.state;
        $('.cap', t).textContent = s.name + (s.width ? '  ' + s.width + 'x' + s.height : '');
        t.title = s.input + ' / ' + s.name;
        if (s.hasThumb && t.getAttribute('data-t') !== String(s.thumbTimeMs)) {
          var img = $('img', t);
          if (!img) { img = document.createElement('img'); img.alt = s.name; t.replaceChild(img, $('.noimg', t)); }
          img.src = '/api/thumb/' + enc(s.key) + '.jpg?t=' + s.thumbTimeMs;
          t.setAttribute('data-t', String(s.thumbTimeMs));
        }
        box.appendChild(t);
      });
      Object.keys(tiles).forEach(function (k) { if (!seen[k]) { if (tiles[k].parentNode) box.removeChild(tiles[k]); delete tiles[k]; } });
      if (!list.length) box.innerHTML = '<div class="empty">No services.</div>';
    }).catch(fail);
  };
};
)MATS",
    // ---------------------------------------------------------------- video quality: chart + gauges
    R"MATS(
var SERIES = [{ i: 1, name: 'Blocking', color: '#d64545' }, { i: 2, name: 'Blurring', color: '#2f9e44' }, { i: 3, name: 'Ringing', color: '#3b5bdb' }];
function niceMax(v) {
  if (!(v > 0)) return 1;
  var p = Math.pow(10, Math.floor(Math.log(v) / Math.LN10)), n = v / p;
  return (n <= 1 ? 1 : n <= 2 ? 2 : n <= 5 ? 5 : 10) * p;
}
function lineChart(el, rows) {
  if (!rows.length) { el.innerHTML = '<div class="empty">No samples yet.</div>'; return; }
  var W = Math.max(320, el.clientWidth || 800), H = 270, m = { l: 46, r: 70, t: 12, b: 26 }, w = W - m.l - m.r, h = H - m.t - m.b;
  var t0 = rows[0][0], t1 = rows[rows.length - 1][0], span = Math.max(1, t1 - t0);
  var maxP = 0, maxB = 0;
  rows.forEach(function (r) { maxP = Math.max(maxP, r[1], r[2], r[3]); maxB = Math.max(maxB, r[4]); });
  maxP = Math.min(100, niceMax(maxP * 1.1)); maxB = niceMax(maxB * 1.1);
  function X(t) { return m.l + (t - t0) / span * w; }
  function YP(v) { return m.t + h - Math.min(v, maxP) / maxP * h; }
  function YB(v) { return m.t + h - v / maxB * h; }
  var step = Math.max(1, Math.floor(rows.length / (w * 1.5)));
  function path(idx, Y) {
    var d = '';
    for (var k = 0; k < rows.length; k += step) d += (d ? 'L' : 'M') + X(rows[k][0]).toFixed(1) + ',' + Y(rows[k][idx]).toFixed(1);
    var last = rows[rows.length - 1];
    return d + 'L' + X(last[0]).toFixed(1) + ',' + Y(last[idx]).toFixed(1);
  }
  var s = '<svg viewBox="0 0 ' + W + ' ' + H + '" height="' + H + '">';
  for (var g = 0; g <= 4; g++) {
    var y = m.t + h - g / 4 * h;
    s += '<line class="gridl" x1="' + m.l + '" x2="' + (m.l + w) + '" y1="' + y + '" y2="' + y + '"/>';
    s += '<text class="axis" x="' + (m.l - 6) + '" y="' + (y + 3) + '" text-anchor="end">' + num(maxP * g / 4, 0) + ' %</text>';
    s += '<text class="axis" x="' + (m.l + w + 6) + '" y="' + (y + 3) + '">' + (maxB * g / 4 / 1e6).toFixed(maxB >= 4e6 ? 0 : 1) + ' Mbps</text>';
  }
  for (var x = 0; x <= 6; x++) {
    var tt = t0 + span * x / 6;
    s += '<text class="axis" x="' + X(tt) + '" y="' + (H - 6) + '" text-anchor="middle">' + hms(tt) + '</text>';
  }
  s += '<path d="' + path(4, YB) + '" fill="none" stroke="#9aa5b1" stroke-width="1.5" stroke-dasharray="4 3"/>';
  SERIES.forEach(function (se) { s += '<path d="' + path(se.i, YP) + '" fill="none" stroke="' + se.color + '" stroke-width="2"/>'; });
  s += '<line id="cur" x1="0" x2="0" y1="' + m.t + '" y2="' + (m.t + h) + '" stroke="#555" stroke-dasharray="2 2" visibility="hidden"/>';
  s += '<rect id="hit" x="' + m.l + '" y="' + m.t + '" width="' + w + '" height="' + h + '" fill="transparent"/></svg><div class="tip"></div>';
  el.innerHTML = s;
  var tip = $('.tip', el), cur = $('#cur', el), svg = $('svg', el);
  $('#hit', el).addEventListener('mousemove', function (e) {
    var r = svg.getBoundingClientRect(), px = (e.clientX - r.left) * W / r.width;
    var t = t0 + (px - m.l) / w * span, lo = 0, hi = rows.length - 1;
    while (hi - lo > 1) { var mid = (lo + hi) >> 1; if (rows[mid][0] < t) lo = mid; else hi = mid; }
    var row = Math.abs(rows[lo][0] - t) < Math.abs(rows[hi][0] - t) ? rows[lo] : rows[hi];
    cur.setAttribute('x1', X(row[0])); cur.setAttribute('x2', X(row[0])); cur.setAttribute('visibility', 'visible');
    tip.innerHTML = '<b>' + new Date(row[0]).toLocaleString() + '</b><br>' + SERIES.map(function (se) {
      return '<span style="color:' + se.color + '">&#9679;</span> ' + se.name + ': ' + num(row[se.i], 2) + ' %';
    }).join('<br>') + '<br><span style="color:#9aa5b1">&#9679;</span> Bitrate: ' + rate(row[4]);
    tip.style.display = 'block';
    var left = (X(row[0]) * r.width / W) + 12;
    if (left > r.width - 180) left -= 200;
    tip.style.left = left + 'px'; tip.style.top = '20px';
  });
  $('#hit', el).addEventListener('mouseleave', function () { tip.style.display = 'none'; cur.setAttribute('visibility', 'hidden'); });
}
function gauge(el, title, g) {
  var v = g ? g.value : 0, p = Math.max(0, Math.min(100, v)) / 100, a = Math.PI * (1 - p);
  var cx = 80, cy = 78, r = 58, x = cx + r * Math.cos(a), y = cy - r * Math.sin(a);
  var col = v < 20 ? '#2f9e44' : v < 50 ? '#f0b429' : '#d64545';
  var s = '<div class="gauge"><div class="gt">' + esc(title) + '</div><svg width="160" height="96" viewBox="0 0 160 96">' +
    '<path d="M22,78 A58,58 0 0 1 138,78" fill="none" stroke="#e3e8ee" stroke-width="14"/>' +
    (p > 0 ? '<path d="M22,78 A58,58 0 0 1 ' + x.toFixed(1) + ',' + y.toFixed(1) + '" fill="none" stroke="' + col + '" stroke-width="14"/>' : '') +
    '<text x="80" y="72" text-anchor="middle" font-size="18" font-weight="600">' + num(v, 1) + ' %</text>' +
    '<text x="22" y="94" text-anchor="middle" font-size="10" fill="#6b7a8c">0</text><text x="138" y="94" text-anchor="middle" font-size="10" fill="#6b7a8c">100</text></svg>' +
    '<div class="mm">Min: ' + (g ? num(g.min, 2) : '-') + ' %, Max: ' + (g ? num(g.max, 2) : '-') + ' %</div></div>';
  el.innerHTML = s;
}
PAGES.Videoquality = function (app, arg) {
  app.innerHTML = '<div class="toolbar">Service <select id="svc"></select></div><h2 class="center" id="vqt"></h2>' +
    '<div class="panel"><div class="ptitle">Video quality</div><div id="chart" class="chart"></div><div class="legend">' +
    SERIES.map(function (se) { return '<span><i style="background:' + se.color + '"></i>' + se.name + '</span>'; }).join('') +
    '<span><i style="background:#9aa5b1"></i>Bitrate</span></div></div>' +
    '<div class="vqrow"><div class="panel"><div class="ptitle">Actual</div><div class="gwrap"><div id="g1"></div><div id="g2"></div><div id="g3"></div></div></div>' +
    '<div class="panel"><div class="ptitle">Current picture</div><img id="vimg" alt=""><div id="vinfo" class="center muted"></div></div></div>';
  var key = arg, lastThumb = '';
  $('#svc', app).addEventListener('change', function (e) { location.hash = '#/Videoquality/' + enc(e.target.value); });
  api('/api/services').then(function (list) {
    if (!key && list.length) {
      var withVq = list.filter(function (s) { return s.hasVq; });
      key = (withVq[0] || list[0]).key;
    }
    $('#svc').innerHTML = list.map(function (s) {
      return '<option value="' + esc(s.key) + '"' + (s.key === key ? ' selected' : '') + '>' + esc(s.input + ' / ' + s.name) + '</option>';
    }).join('');
    tick();
  }).catch(fail);
  S.refresh = function () {
    if (!key) { $('#chart').innerHTML = '<div class="empty">No service selected.</div>'; return; }
    api('/api/vq/' + enc(key)).then(function (d) {
      if (!$('#chart')) return;
      $('#vqt').textContent = (d.name || key) + (d.videoPid >= 0 ? ' (PID: ' + d.videoPid + ')' : '');
      lineChart($('#chart'), d.samples || []);
      var a = d.actual || {};
      gauge($('#g1'), 'Blocking', a.blocking); gauge($('#g2'), 'Blurring', a.blurring); gauge($('#g3'), 'Ringing', a.ringing);
      var img = $('#vimg');
      if (d.hasThumb) {
        var src = '/api/thumb/' + enc(key) + '.jpg?t=' + (a.timeMs || Date.now());
        if (src !== lastThumb) { img.src = src; lastThumb = src; }
        img.style.display = '';
      } else img.style.display = 'none';
      $('#vinfo').textContent = 'Resolution: ' + (d.width ? d.width + 'x' + d.height : '-') + ', Bitrate: ' + rate(a.bitrateBps || d.bitrateBps) +
        (d.videoCodec ? ', ' + d.videoCodec : '');
    }).catch(function (e) { fail(e); if ($('#chart')) $('#chart').innerHTML = '<div class="empty">No data for this service.</div>'; });
  };
};
)MATS",
    // ---------------------------------------------------------------- loudness, ETR 290, setup, help
    R"MATS(
PAGES.Loudness = function (app) {
  app.innerHTML = '<h2 class="section" id="lt">Loudness</h2><table class="grid"><thead><tr><th>Input</th><th>Service</th><th>PID</th><th>Audio</th>' +
    '<th>Momentary (LUFS)</th><th>Short-term (LUFS)</th><th>Integrated (LUFS)</th><th>LRA (LU)</th><th>True peak (dBTP)</th><th>Updated</th></tr></thead><tbody id="lb"></tbody></table>';
  S.refresh = function () {
    api('/api/loudness').then(function (d) {
      if (!$('#lb')) return;
      $('#lt').textContent = 'Loudness — target ' + num(d.target, 1) + ' LUFS ±' + num(d.tolerance, 1) + ' LU, true peak ≤ ' + num(d.truePeakMax, 1) + ' dBTP';
      function cell(r, k, dig) { return '<td class="' + (r.ok[k] ? 'ok' : 'bad') + '">' + num(r[k], dig) + '</td>'; }
      $('#lb').innerHTML = d.rows.length ? d.rows.map(function (r) {
        return '<tr><td>' + esc(r.input) + '</td><td>' + esc(r.service) + '</td><td>' + (r.pid >= 0 ? r.pid : '-') + '</td><td>' + esc(r.label) + '</td>' +
          cell(r, 'momentary', 1) + cell(r, 'shortTerm', 1) + cell(r, 'integrated', 1) + cell(r, 'lra', 1) + cell(r, 'truePeak', 1) + '<td>' + esc(r.time) + '</td></tr>';
      }).join('') : '<tr><td colspan="10" class="muted">No loudness measurements.</td></tr>';
    }).catch(fail);
  };
};

PAGES.Etr290 = function (app, arg) {
  app.innerHTML = '<div class="etr" id="etr"></div>';
  S.refresh = function () {
    api(arg ? '/api/etr290/' + enc(arg) : '/api/etr290').then(function (d) {
      var box = $('#etr');
      if (!box) return;
      var list = Array.isArray(d) ? d : [d];
      box.innerHTML = list.length ? list.map(function (inp) {
        return '<div class="panel"><div class="ptitle"><a href="#/Etr290/' + enc(inp.id) + '">' + esc(inp.input) + '</a></div><div class="etrcols">' +
          inp.priorities.map(function (p) {
            return '<div><h4><span class="led ' + p.state + '"></span>Priority ' + p.priority + '</h4>' + p.checks.map(function (c) {
              return '<div class="chk" title="' + esc(c.message || '') + (c.last ? ' (last ' + esc(c.last) + ')' : '') + '"><span class="led ' + c.state +
                '"></span><span class="n">' + esc(c.code.replace(/_/g, ' ')) + '</span><span class="c">' + c.count + '</span></div>';
            }).join('') + '</div>';
          }).join('') + '</div>' + (inp.seen ? '' : '<div class="muted">No ETR 290 events received for this input yet.</div>') + '</div>';
      }).join('') : '<div class="empty">No inputs.</div>';
    }).catch(fail);
  };
};

function kv(obj) {
  return '<table class="kv">' + Object.keys(obj).map(function (k) {
    var v = obj[k];
    return '<tr><td>' + esc(k) + '</td><td>' + esc(typeof v === 'object' ? JSON.stringify(v) : v) + '</td></tr>';
  }).join('') + '</table>';
}
PAGES.Setup = function (app) {
  app.innerHTML = '<div id="setup" class="empty">Loading&#8230;</div>';
  api('/api/setup').then(function (d) {
    var t = d.snmpTargets || [];
    var html = '<div class="vqrow"><div class="panel"><div class="ptitle">SNMP trap targets</div><table class="grid"><thead><tr><th>Host</th><th>Port</th>' +
      '<th>Community</th><th>Version</th><th>Inform</th></tr></thead><tbody>' + (t.length ? t.map(function (x) {
        return '<tr><td>' + esc(x.host) + '</td><td>' + x.port + '</td><td>' + esc(x.community) + '</td><td>v' + (x.version === 1 ? '1' : '2c') +
          '</td><td>' + (x.inform ? 'yes' : 'no') + '</td></tr>';
      }).join('') : '<tr><td colspan="5" class="muted">No trap targets configured.</td></tr>') + '</tbody></table></div>' +
      '<div class="panel"><div class="ptitle">Thresholds</div>' + kv(d.thresholds || {}) + '<div class="ptitle" style="margin-top:10px">Dashboard</div>' +
      kv(d.dashboard || {}) + '</div></div>' +
      '<div class="panel"><div class="ptitle">Monitor configuration (JSON)</div><textarea class="cfg" id="cfg"' + (d.editable ? '' : ' readonly') + '></textarea>' +
      (d.editable ? '<div class="toolbar">' + (d.tokenRequired ? 'Token <input type="password" id="tok">' : '') +
        '<button id="save">Apply configuration</button><span id="msg" class="msg"></span></div>' : '<div class="muted">Read-only (editing disabled on the server).</div>') + '</div>';
    $('#setup').className = '';
    $('#setup').innerHTML = html;
    $('#cfg').value = JSON.stringify(d.config || {}, null, 2);
    if (d.editable) $('#save').addEventListener('click', function () {
      var msg = $('#msg'), body;
      try { body = JSON.stringify({ config: JSON.parse($('#cfg').value) }); } catch (e) { msg.className = 'msg bad'; msg.textContent = 'Invalid JSON: ' + e.message; return; }
      var h = { 'Content-Type': 'application/json' };
      if ($('#tok')) h['X-MATS-Token'] = $('#tok').value;
      fetch('/api/setup', { method: 'POST', headers: h, body: body }).then(function (r) { return r.json().then(function (j) { return [r.ok, j]; }); })
        .then(function (res) { msg.className = 'msg ' + (res[0] ? 'ok' : 'bad'); msg.textContent = res[0] ? 'Applied.' : (res[1].error || 'failed'); })
        .catch(function (e) { msg.className = 'msg bad'; msg.textContent = String(e); });
    });
  }).catch(function (e) { $('#setup').textContent = 'Cannot load setup: ' + e; });
};

PAGES.Help = function (app) {
  var apis = ['/api/status', '/api/inputs', '/api/services', '/api/alarms?since=&limit=', '/api/etr290', '/api/etr290/&lt;input&gt;',
             '/api/vq/&lt;service&gt;?since=', '/api/loudness', '/api/thumb/&lt;service&gt;.jpg', '/api/setup', '/api/events?limit=&source=&category=',
             '/api/alarms/active', '/metrics'];
  app.innerHTML = '<div class="panel"><div class="ptitle">MATS Monitor</div><p>Remote 24/7 monitoring dashboard of the MediaAnalyzeTool monitoring engine. ' +
    'Cards on the home page turn amber on warnings and red on alarms; click a program to open its video quality page. ' +
    'Pages refresh automatically every ' + (S.poll / 1000) + ' s.</p><p>JSON REST API:</p><ul>' +
    apis.map(function (a) { return '<li><code>' + a + '</code></li>'; }).join('') + '</ul></div>';
};
})();
)MATS"};

std::string join(const char* const* chunks, size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) s += chunks[i];
  return s;
}

template <size_t N>
std::string joinAll(const char* const (&chunks)[N]) {
  return join(chunks, N);
}

template <size_t N>
void sizes(const char* const (&chunks)[N], std::vector<size_t>* out) {
  for (size_t i = 0; i < N; ++i) out->push_back(std::char_traits<char>::length(chunks[i]));
}

}  // namespace

std::string WebDashboard::indexHtml() { return joinAll(kIndexHtml); }
std::string WebDashboard::appCss() { return joinAll(kCss); }
std::string WebDashboard::appJs() { return joinAll(kJs); }

std::vector<size_t> WebDashboard::assetChunkSizes() {
  std::vector<size_t> v;
  sizes(kIndexHtml, &v);
  sizes(kCss, &v);
  sizes(kJs, &v);
  return v;
}

}  // namespace monitor
}  // namespace mats
