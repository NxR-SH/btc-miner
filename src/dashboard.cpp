#include "btcminer/dashboard.hpp"

#include <chrono>
#include <cstdio>
#include <set>
#include <sstream>

#include "btcminer/json.hpp"
#include "btcminer/logger.hpp"

namespace btcminer {

namespace {

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

// Number with fixed precision, or null when the reading is unavailable.
std::string num_or_null(bool ok, double value, int precision) {
    if (!ok) return "null";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.*f", precision, value);
    return buf;
}

bool valid_command(const std::string& cmd) {
    return cmd == "pause" || cmd == "resume" || cmd == "stop" ||
           cmd == "restart";
}

}  // namespace

std::string to_json(const MachineReport& r) {
    std::ostringstream out;
    out << "{\"id\":\"" << json_escape(r.id) << "\""
        << ",\"address\":\"" << json_escape(r.address) << "\""
        << ",\"status\":\"" << json_escape(r.status) << "\""
        << ",\"gpu_name\":\"" << json_escape(r.gpu_name) << "\"";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f", r.hashrate);
    out << ",\"hashrate\":" << buf;
    std::snprintf(buf, sizeof(buf), "%.1f", r.cpu_hashrate);
    out << ",\"cpu_hashrate\":" << buf;
    std::snprintf(buf, sizeof(buf), "%.1f", r.gpu_hashrate);
    out << ",\"gpu_hashrate\":" << buf;
    out << ",\"cpu_temp\":" << num_or_null(r.cpu_temp_ok, r.cpu_temp_c, 1);
    out << ",\"gpu_temp\":" << num_or_null(r.gpu_temp_ok, r.gpu_temp_c, 1);
    out << ",\"cpu_power\":" << num_or_null(r.cpu_power_ok, r.cpu_power_w, 1);
    out << ",\"gpu_power\":" << num_or_null(r.gpu_power_ok, r.gpu_power_w, 1);
    out << ",\"cpu_usage\":" << num_or_null(r.cpu_usage_ok, r.cpu_usage, 2);
    out << ",\"gpu_usage\":" << num_or_null(r.gpu_usage_ok, r.gpu_usage, 2);
    out << ",\"threads\":" << r.threads;
    out << ",\"total_hashes\":" << r.total_hashes;
    out << ",\"accepted\":" << r.accepted;
    out << ",\"rejected\":" << r.rejected;
    out << ",\"uptime_s\":" << r.uptime_s;
    out << "}";
    return out.str();
}

Dashboard::Dashboard(std::string defined_address)
    : address_(std::move(defined_address)) {}

Dashboard::~Dashboard() { stop(); }

bool Dashboard::start(uint16_t port, std::string* error) {
    return server_.start(
        port, [this](const HttpRequest& req) { return handle(req); }, error);
}

void Dashboard::stop() { server_.stop(); }

std::string Dashboard::report(const MachineReport& report) {
    std::lock_guard<std::mutex> lock(mtx_);
    MachineReport stored = report;
    stored.last_seen_ms = now_ms();
    std::string id = stored.id.empty() ? "unknown" : stored.id;
    machines_[id] = stored;

    std::string command;
    auto it = commands_.find(id);
    if (it != commands_.end() && !it->second.empty()) {
        command = it->second.front();
        it->second.pop_front();
        if (it->second.empty()) commands_.erase(it);
    }
    return command;
}

bool Dashboard::enqueue_command(const std::string& machine_id,
                                const std::string& command) {
    if (!valid_command(command)) return false;
    std::lock_guard<std::mutex> lock(mtx_);
    if (machines_.find(machine_id) == machines_.end()) return false;
    commands_[machine_id].push_back(command);
    LOG_INFO << "dashboard: queued '" << command << "' for machine "
             << machine_id;
    return true;
}

// --- API -------------------------------------------------------------------------

std::string Dashboard::machines_json() const {
    std::lock_guard<std::mutex> lock(mtx_);
    const int64_t now = now_ms();

    double global_hashrate = 0.0;
    std::ostringstream out;
    out << "{\"defined_address\":\"" << json_escape(address_)
        << "\",\"global_hashrate\":";
    char buf[64];

    // First pass: global hashrate over online machines.
    for (const auto& [id, m] : machines_) {
        if (now - m.last_seen_ms <= 10000) global_hashrate += m.hashrate;
    }
    std::snprintf(buf, sizeof(buf), "%.1f", global_hashrate);
    out << buf << ",\"machines\":[";

    bool first = true;
    for (const auto& [id, m] : machines_) {
        if (!first) out << ",";
        first = false;
        const bool online = (now - m.last_seen_ms <= 10000);
        out << "{\"id\":\"" << json_escape(id) << "\""
            << ",\"address\":\"" << json_escape(m.address) << "\""
            << ",\"online\":" << (online ? "true" : "false")
            << ",\"status\":\"" << json_escape(m.status) << "\""
            << ",\"gpu_name\":\"" << json_escape(m.gpu_name) << "\"";
        std::snprintf(buf, sizeof(buf), "%.1f", m.hashrate);
        out << ",\"hashrate\":" << buf;
        std::snprintf(buf, sizeof(buf), "%.1f", m.cpu_hashrate);
        out << ",\"cpu_hashrate\":" << buf;
        std::snprintf(buf, sizeof(buf), "%.1f", m.gpu_hashrate);
        out << ",\"gpu_hashrate\":" << buf;
        out << ",\"cpu_temp\":" << num_or_null(m.cpu_temp_ok, m.cpu_temp_c, 1);
        out << ",\"gpu_temp\":" << num_or_null(m.gpu_temp_ok, m.gpu_temp_c, 1);
        out << ",\"cpu_power\":" << num_or_null(m.cpu_power_ok, m.cpu_power_w, 1);
        out << ",\"gpu_power\":" << num_or_null(m.gpu_power_ok, m.gpu_power_w, 1);
        out << ",\"cpu_usage\":" << num_or_null(m.cpu_usage_ok, m.cpu_usage, 2);
        out << ",\"gpu_usage\":" << num_or_null(m.gpu_usage_ok, m.gpu_usage, 2);
        out << ",\"threads\":" << m.threads;
        out << ",\"total_hashes\":" << m.total_hashes;
        out << ",\"accepted\":" << m.accepted;
        out << ",\"rejected\":" << m.rejected;
        out << ",\"uptime_s\":" << m.uptime_s;
        out << ",\"last_seen_ms\":" << m.last_seen_ms;
        out << "}";
    }
    out << "]}";
    return out.str();
}

HttpResponse Dashboard::handle(const HttpRequest& request) {
    HttpResponse response;
    response.content_type = "application/json; charset=utf-8";

    if (request.method == "GET" && request.path == "/") {
        response.content_type = "text/html; charset=utf-8";
        response.body = html_page();
        return response;
    }

    if (request.method == "GET" && request.path == "/api/machines") {
        response.body = machines_json();
        return response;
    }

    if (request.method == "GET" && request.path == "/api/command") {
        // /api/command?machine=ID&cmd=pause
        std::string machine, cmd;
        std::istringstream qs(request.query);
        std::string pair;
        while (std::getline(qs, pair, '&')) {
            const size_t eq = pair.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = pair.substr(0, eq);
            const std::string value = pair.substr(eq + 1);
            if (key == "machine") machine = value;
            if (key == "cmd") cmd = value;
        }
        if (machine.empty() || cmd.empty()) {
            response.status = 400;
            response.body = "{\"ok\":false,\"error\":\"missing machine or cmd\"}";
            return response;
        }
        if (enqueue_command(machine, cmd)) {
            response.body = "{\"ok\":true}";
        } else {
            response.status = 404;
            response.body =
                "{\"ok\":false,\"error\":\"unknown machine or invalid command\"}";
        }
        return response;
    }

    if (request.method == "POST" && request.path == "/api/report") {
        bool ok = false;
        json::Value body = json::parse(request.body, &ok);
        if (!ok || !body.is_object()) {
            response.status = 400;
            response.body = "{\"ok\":false,\"error\":\"bad json\"}";
            return response;
        }
        MachineReport incoming;
        incoming.id = body["id"].as_string();
        incoming.address = body["address"].as_string();
        incoming.status = body["status"].as_string();
        incoming.gpu_name = body["gpu_name"].as_string();
        incoming.hashrate = body["hashrate"].as_number(0.0);
        incoming.cpu_hashrate = body["cpu_hashrate"].as_number(0.0);
        incoming.gpu_hashrate = body["gpu_hashrate"].as_number(0.0);
        incoming.cpu_temp_ok = body["cpu_temp"].is_number();
        incoming.cpu_temp_c = body["cpu_temp"].as_number(0.0);
        incoming.gpu_temp_ok = body["gpu_temp"].is_number();
        incoming.gpu_temp_c = body["gpu_temp"].as_number(0.0);
        incoming.cpu_power_ok = body["cpu_power"].is_number();
        incoming.cpu_power_w = body["cpu_power"].as_number(0.0);
        incoming.gpu_power_ok = body["gpu_power"].is_number();
        incoming.gpu_power_w = body["gpu_power"].as_number(0.0);
        incoming.cpu_usage_ok = body["cpu_usage"].is_number();
        incoming.cpu_usage = body["cpu_usage"].as_number(0.0);
        incoming.gpu_usage_ok = body["gpu_usage"].is_number();
        incoming.gpu_usage = body["gpu_usage"].as_number(0.0);
        incoming.threads = static_cast<unsigned>(body["threads"].as_number(0.0));
        incoming.total_hashes =
            static_cast<uint64_t>(body["total_hashes"].as_number(0.0));
        incoming.accepted = static_cast<uint64_t>(body["accepted"].as_number(0.0));
        incoming.rejected = static_cast<uint64_t>(body["rejected"].as_number(0.0));
        incoming.uptime_s = static_cast<uint64_t>(body["uptime_s"].as_number(0.0));

        if (incoming.id.empty()) {
            response.status = 400;
            response.body = "{\"ok\":false,\"error\":\"missing id\"}";
            return response;
        }

        const std::string command = this->report(incoming);
        if (command.empty()) {
            response.body = "{\"ok\":true,\"command\":null}";
        } else {
            response.body = "{\"ok\":true,\"command\":\"" + command + "\"}";
        }
        return response;
    }

    response.status = 404;
    response.content_type = "text/plain; charset=utf-8";
    response.body = "not found";
    return response;
}

// --- Embedded page ---------------------------------------------------------------

std::string Dashboard::html_page() {
    return R"HTML(<!doctype html>
<html lang="fr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>btcminer — dashboard</title>
<style>
:root{--bg:#0d1117;--card:#161b22;--border:#30363d;--text:#e6edf3;--muted:#8b949e;--ok:#3fb950;--warn:#d29922;--bad:#f85149;--accent:#58a6ff}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--text);font:14px/1.5 system-ui,-apple-system,"Segoe UI",sans-serif}
header{padding:18px 24px;border-bottom:1px solid var(--border);display:flex;flex-wrap:wrap;gap:16px;align-items:center;justify-content:space-between}
h1{font-size:18px;margin:0;font-weight:600}
h1 span{color:var(--accent)}
.addr{display:flex;gap:8px;align-items:center;color:var(--muted);font-size:13px}
select{background:var(--card);color:var(--text);border:1px solid var(--border);border-radius:6px;padding:6px 10px;font-size:14px;max-width:420px}
.kpis{display:flex;gap:12px;flex-wrap:wrap;padding:16px 24px}
.kpi{background:var(--card);border:1px solid var(--border);border-radius:8px;padding:12px 18px;min-width:170px}
.kpi .label{color:var(--muted);font-size:11px;text-transform:uppercase;letter-spacing:.07em}
.kpi .value{font-size:24px;font-weight:600;margin-top:4px}
.wrap{padding:0 24px 24px;overflow-x:auto}
table{width:100%;border-collapse:collapse;background:var(--card);border:1px solid var(--border);border-radius:8px}
th,td{padding:10px 12px;text-align:left;border-bottom:1px solid var(--border);white-space:nowrap}
th{color:var(--muted);font-size:11px;text-transform:uppercase;letter-spacing:.05em;background:#1c2129}
tr:last-child td{border-bottom:none}
tr:hover td{background:#1c2129}
.badge{padding:2px 10px;border-radius:999px;font-size:12px;font-weight:600;display:inline-block}
.running{background:#1f6f31;color:#aff5b4}.paused{background:#5c4400;color:#f2cc60}
.stopped{background:#6e2323;color:#ffb3ad}.offline{background:#30363d;color:#8b949e}
.actions button{background:#21262d;color:var(--text);border:1px solid var(--border);border-radius:6px;padding:5px 10px;margin-right:6px;cursor:pointer;font-size:13px}
.actions button:hover{border-color:var(--accent);color:var(--accent)}
.na{color:var(--muted)}
.sub{color:var(--muted);font-size:12px}
footer{color:var(--muted);font-size:12px;padding:4px 24px 24px}
</style>
</head>
<body>
<header>
  <h1>⛏ btcminer <span>dashboard</span></h1>
  <div class="addr">Adresse BTC :
    <select id="addr" onchange="render()"></select>
  </div>
</header>
<div class="kpis">
  <div class="kpi"><div class="label">Hashrate global</div><div class="value" id="k-global">—</div></div>
  <div class="kpi"><div class="label">Hashrate de l'adresse</div><div class="value" id="k-addr">—</div></div>
  <div class="kpi"><div class="label">Machines en ligne</div><div class="value" id="k-count">—</div></div>
  <div class="kpi"><div class="label">Parts acceptées / rejetées</div><div class="value" id="k-shares">—</div></div>
</div>
<div class="wrap">
<table>
<thead><tr>
  <th>Machine</th><th>Statut</th><th>Hashrate</th><th>CPU</th><th>GPU</th>
  <th>Temp CPU</th><th>Temp GPU</th><th>Puiss. CPU</th><th>Puiss. GPU</th>
  <th>Charge CPU</th><th>Uptime</th><th>Dernier rapport</th><th>Actions</th>
</tr></thead>
<tbody id="rows"><tr><td colspan="13" class="sub">en attente des machines…</td></tr></tbody>
</table>
</div>
<footer>Chaque machine pousse ses mesures toutes les 3 s ; les commandes (pause / reprise / stop / restart) lui sont renvoyées dans la réponse de son prochain rapport.</footer>
<script>
let data = {machines: [], defined_address: ""};
let selected = null;

function fmtHr(v){
  if (v == null || isNaN(v)) return "—";
  const u = ["H/s","KH/s","MH/s","GH/s","TH/s"];
  let i = 0;
  while (v >= 1000 && i < u.length - 1){ v /= 1000; i++; }
  return (v < 10 ? v.toFixed(2) : v < 1000 ? v.toFixed(1) : Math.round(v)) + " " + u[i];
}
function fmtTemp(v){ return v == null ? '<span class="na">n/a</span>' : v.toFixed(1) + " °C"; }
function fmtPower(v){ return v == null ? '<span class="na">n/a</span>' : v.toFixed(1) + " W"; }
function fmtPct(v){ return v == null ? '<span class="na">n/a</span>' : Math.round(v * 100) + " %"; }
function fmtUptime(s){
  s = Math.max(0, Math.floor(s));
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
  if (h > 0) return h + " h " + m + " min";
  if (m > 0) return m + " min " + (s % 60) + " s";
  return s + " s";
}
function fmtSeen(ms){
  const d = Math.max(0, Date.now() - ms);
  if (d < 15000) return "à l'instant";
  if (d < 60000) return "il y a " + Math.floor(d / 1000) + " s";
  return "il y a " + Math.floor(d / 60000) + " min";
}
function esc(s){ return String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c])); }

function render(){
  const addrs = [...new Set(data.machines.map(m => m.address).filter(Boolean))];
  if (addrs.length === 0) addrs.push(data.defined_address || "—");
  if (!selected || !addrs.includes(selected))
    selected = addrs.includes(data.defined_address) ? data.defined_address : addrs[0];
  const sel = document.getElementById("addr");
  sel.innerHTML = addrs.map(a => '<option' + (a === selected ? " selected" : "") + ">" + esc(a) + "</option>").join("");

  const mine = data.machines.filter(m => m.address === selected);
  const online = mine.filter(m => m.online);

  document.getElementById("k-global").textContent = fmtHr(data.global_hashrate);
  document.getElementById("k-addr").textContent =
    fmtHr(online.reduce((s, m) => s + m.hashrate, 0));
  document.getElementById("k-count").textContent = online.length + " / " + mine.length;
  document.getElementById("k-shares").textContent =
    mine.reduce((s, m) => s + m.accepted, 0) + " / " + mine.reduce((s, m) => s + m.rejected, 0);

  if (mine.length === 0){
    document.getElementById("rows").innerHTML =
      '<tr><td colspan="13" class="sub">aucune machine pour cette adresse — lancez btcminer avec --report-to http://&lt;hote&gt;:&lt;port&gt;</td></tr>';
    return;
  }

  document.getElementById("rows").innerHTML = mine.map(m => {
    let badge;
    if (!m.online) badge = '<span class="badge offline">hors ligne</span>';
    else if (m.status === "running") badge = '<span class="badge running">en minage</span>';
    else if (m.status === "paused") badge = '<span class="badge paused">en pause</span>';
    else badge = '<span class="badge stopped">arrêtée</span>';

    let actions = '<span class="na">—</span>';
    if (m.online){
      const btn = (c, label) =>
        '<button onclick="cmd(\'' + encodeURIComponent(m.id) + '\',\'' + c + '\')">' + label + "</button>";
      if (m.status === "running") actions = btn("pause","Pause") + btn("stop","Stop") + btn("restart","Restart");
      else if (m.status === "paused") actions = btn("resume","Reprendre") + btn("stop","Stop") + btn("restart","Restart");
      else actions = btn("restart","Démarrer");
    }

    const gpuLabel = m.gpu_name ? esc(m.gpu_name) : '<span class="na">CPU seul</span>';
    return "<tr>" +
      "<td><b>" + esc(m.id) + "</b><br><span class='sub'>" + gpuLabel + "</span></td>" +
      "<td>" + badge + "</td>" +
      "<td><b>" + fmtHr(m.hashrate) + "</b></td>" +
      "<td>" + fmtHr(m.cpu_hashrate) + "</td>" +
      "<td>" + (m.gpu_hashrate > 0 ? fmtHr(m.gpu_hashrate) : '<span class="na">n/a</span>') + "</td>" +
      "<td>" + fmtTemp(m.cpu_temp) + "</td>" +
      "<td>" + fmtTemp(m.gpu_temp) + "</td>" +
      "<td>" + fmtPower(m.cpu_power) + "</td>" +
      "<td>" + fmtPower(m.gpu_power) + "</td>" +
      "<td>" + fmtPct(m.cpu_usage) + "</td>" +
      "<td>" + fmtUptime(m.uptime_s) + "</td>" +
      "<td>" + fmtSeen(m.last_seen_ms) + "</td>" +
      '<td class="actions">' + actions + "</td>" +
      "</tr>";
  }).join("");
}

function cmd(id, c){
  fetch("/api/command?machine=" + id + "&cmd=" + c)
    .then(r => r.json())
    .then(j => { if (!j.ok) alert("Commande refusée : " + (j.error || "erreur")); })
    .catch(e => alert("Erreur réseau : " + e));
}

async function refresh(){
  try {
    const r = await fetch("/api/machines");
    data = await r.json();
    render();
  } catch (e) { /* dashboard momentanément indisponible */ }
}
refresh();
setInterval(refresh, 3000);
</script>
</body>
</html>
)HTML";
}

}  // namespace btcminer
