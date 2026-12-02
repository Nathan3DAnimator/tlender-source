// Relay de reports do Tlender e da Real Engine (Cloudflare Worker).
//
// O Tlender e a Real Engine mandam bug reports, crash reports e sugestões para cá; o Worker guarda os arquivos numa
// pasta do repositório privado de reports e abre uma issue com o texto. O token do GitHub fica só aqui (segredo do
// Worker), restrito a esse repositório (Contents e Issues). Nada do usuário é guardado além do que ele mandou e do
// estado/país de onde veio (geolocalização da Cloudflare, coordenadas arredondadas a ~100 km; nunca o IP nem a cidade).
//
// Variáveis do Worker:
//   GITHUB_TOKEN  (segredo)  token fine-grained: só o repositório de reports, Contents + Issues read/write
//   APP_KEY       (segredo)  chave que o Tlender manda no cabeçalho X-Tlender-Key (filtra envios casuais)
//   REPO          (texto)    "dono/tlender-reports"
//   BRANCH        (texto)    opcional, padrão "main"
//   RATE          (KV)       opcional: limite de envios por IP (por hora) e de todos juntos (por dia)
//   USO           (D1)       banco "tlender-uso" (schema.sql): o uso anônimo de POST /ping
//   STATS_TOKEN   (segredo)  quem lê GET /stats (o Reporter) manda "Authorization: Bearer <STATS_TOKEN>"
//
// API: POST /report, corpo JSON
//   { "kind": "bug" | "crash" | "suggestion", "title": "...", "body": "markdown", "version": "0.08",
//     "name": "quem mandou (sugestões)", "produto": "realengine" | "tlender-mobile" (opcional; sem ele: Tlender),
//     "files": [ { "name": "imagem_01.png", "data": "<base64>" } ] }
// Os da Real Engine vão para realengine/bugs/..., realengine/crashes/..., realengine/suggestions/... com a etiqueta
// "realengine" além da do tipo; os do Tlender Mobile (Android) para mobile/... com a etiqueta "tlender-mobile"; os do
// Tlender (PC) ficam em bugs/, crashes/, suggestions/ como antes.
// Resposta: 200 { "ok": true, "id": "<pasta>" } ou 4xx/5xx { "ok": false, "error": "..." }.
//
// Uso anônimo (só com a permissão do usuário no app):
//   POST /ping, cabeçalho X-Tlender-Key, corpo JSON { "uuid": "<v4>", "produto": "tlender" | "tlender-mobile" |
//   "realengine", "plataforma": "windows" | "android" | "linux" | "macos", "versao": "0.25", "evento": "open" |
//   "heartbeat" } -> 204. O país e o estado vêm da Cloudflare (request.cf); o IP nunca é gravado nem logado. Um registro
//   por UUID (upsert); pings do mesmo UUID com menos de 60 s do anterior não escrevem nada.
//   GET /stats[?produto=...], cabeçalho Authorization: Bearer <STATS_TOKEN> -> o resumo (total, online = último ping há
//   menos de 10 min, ativos em 24 h e 7 dias, por produto, por local e por versão).

const KINDS = { bug: "bugs", crash: "crashes", suggestion: "suggestions" };
const MAX_BODY = 200 * 1024;          // texto do report
const MAX_FILES = 8;
const MAX_FILE = 3 * 1024 * 1024;     // por arquivo (já decodificado)
const MAX_TOTAL = 8 * 1024 * 1024;
const RATE_PER_HOUR = 12;            // por IP
const RATE_PER_DAY_ALL = 300;        // todos juntos (o código é aberto: segura spam vindo de muitos IPs)
const FILE_RE = /^[A-Za-z0-9._-]{1,64}$/;
const EXT_OK = /\.(png|jpe?g|txt|md|log|dmp|tlend|rlevel|json)$/i;
const PRODUCTS = {
  realengine: { name: "Real Engine", prefix: "realengine/", label: "realengine" },
  "tlender-mobile": { name: "Tlender Mobile", prefix: "mobile/", label: "tlender-mobile" },
};

// De onde veio, pela geolocalização do IP que a Cloudflare já faz (request.cf): só o estado e o país, mais as
// coordenadas arredondadas para graus inteiros (~100 km, para o globo do visualizador). O IP e a cidade não são guardados.
function originLines(cf) {
  if (!cf || !cf.country || cf.country === "XX" || cf.country === "T1") return "";
  const region = clean(cf.region || "", 60).replace(/[\r\n]+/g, " ").trim();
  const code = clean(cf.regionCode || "", 8).replace(/[^A-Za-z0-9]/g, "");
  const where = (region ? region + (code ? ` (${code})` : "") + ", " : "") + clean(cf.country, 2);
  const lat = parseFloat(cf.latitude), lon = parseFloat(cf.longitude);
  return `- Origem: ${where}\n` +
    (isFinite(lat) && isFinite(lon) ? `- Coordenadas aproximadas: ${Math.round(lat)}, ${Math.round(lon)}\n` : "");
}

function reply(status, obj) {
  return new Response(JSON.stringify(obj), { status, headers: { "content-type": "application/json" } });
}

function clean(s, max) {
  if (typeof s !== "string") return "";
  // sem caracteres de controle (menos quebra de linha e tab), sem menções (@alguém notifica gente no GitHub)
  s = s.replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f]/g, "").replace(/@/g, "@​");
  return s.length > max ? s.slice(0, max) + "\n\n[cortado]" : s;
}

function slug(s) {
  const t = s.normalize("NFD").replace(/[̀-ͯ]/g, "").toLowerCase().replace(/[^a-z0-9]+/g, "-")
    .replace(/^-+|-+$/g, "").slice(0, 40);
  return t || "report";
}

function b64ToBytes(b64) {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function bytesToB64(bytes) {
  let s = "";
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode.apply(null, bytes.subarray(i, i + 0x8000));
  return btoa(s);
}

async function gh(env, method, path, body) {
  const r = await fetch(`https://api.github.com/repos/${env.REPO}${path}`, {
    method,
    headers: {
      authorization: `Bearer ${env.GITHUB_TOKEN}`,
      accept: "application/vnd.github+json",
      "x-github-api-version": "2022-11-28",
      "user-agent": "tlender-report-relay",
      "content-type": "application/json",
    },
    body: body ? JSON.stringify(body) : undefined,
  });
  const text = await r.text();
  let json = null;
  try { json = text ? JSON.parse(text) : null; } catch (e) { /* corpo não JSON */ }
  return { status: r.status, json };
}

// Um commit só com todos os arquivos (Git Data API); tenta de novo se outro envio mexeu na branch ao mesmo tempo.
async function commitFiles(env, files, message) {
  const branch = env.BRANCH || "main";
  for (let attempt = 0; attempt < 4; attempt++) {
    const ref = await gh(env, "GET", `/git/ref/heads/${branch}`);
    if (ref.status !== 200) throw new Error(`ref ${ref.status}`);
    const head = ref.json.object.sha;
    const commit = await gh(env, "GET", `/git/commits/${head}`);
    if (commit.status !== 200) throw new Error(`commit ${commit.status}`);
    const tree = [];
    for (const f of files) {
      const blob = await gh(env, "POST", "/git/blobs", { content: f.b64, encoding: "base64" });
      if (blob.status !== 201) throw new Error(`blob ${blob.status}`);
      tree.push({ path: f.path, mode: "100644", type: "blob", sha: blob.json.sha });
    }
    const t = await gh(env, "POST", "/git/trees", { base_tree: commit.json.tree.sha, tree });
    if (t.status !== 201) throw new Error(`tree ${t.status}`);
    const c = await gh(env, "POST", "/git/commits", { message, tree: t.json.sha, parents: [head] });
    if (c.status !== 201) throw new Error(`new commit ${c.status}`);
    const u = await gh(env, "PATCH", `/git/refs/heads/${branch}`, { sha: c.json.sha, force: false });
    if (u.status === 200) return;
    if (u.status !== 422) throw new Error(`update ref ${u.status}`);
  }
  throw new Error("branch ocupada");
}

async function rateLimited(env, ip) {
  if (!env.RATE) return false;
  const dayKey = `all:${Math.floor(Date.now() / 86400000)}`;
  const day = parseInt((await env.RATE.get(dayKey)) || "0", 10);
  if (day >= RATE_PER_DAY_ALL) return true;
  if (ip) {
    const key = `ip:${ip}:${Math.floor(Date.now() / 3600000)}`;
    const n = parseInt((await env.RATE.get(key)) || "0", 10);
    if (n >= RATE_PER_HOUR) return true;
    await env.RATE.put(key, String(n + 1), { expirationTtl: 7200 });
  }
  await env.RATE.put(dayKey, String(day + 1), { expirationTtl: 172800 });
  return false;
}

// ---- Uso anônimo -------------------------------------------------------------------------------------------------
const USO_PRODUTOS = ["tlender", "tlender-mobile", "realengine"];
const USO_PLATAFORMAS = ["windows", "android", "linux", "macos"];
const USO_EVENTOS = ["open", "heartbeat"];
const UUID_V4 = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;
const VERSAO_RE = /^[0-9A-Za-z._-]{1,24}$/;
const PING_MIN_MS = 60 * 1000;       // pings do mesmo UUID mais próximos que isso não escrevem nada
const ONLINE_MS = 10 * 60 * 1000;    // "online": último ping há menos de 10 min (o app manda a cada 5)

// Só o país e o estado (nada da cidade, das coordenadas nem do IP). Desconhecido / Tor: "".
function usoLocal(cf) {
  const country = cf && typeof cf.country === "string" ? cf.country : "";
  if (!/^[A-Z]{2}$/.test(country) || country === "XX" || country === "T1") return { pais: "", estado: "", codigo: "" };
  const estado = typeof cf.region === "string" ? cf.region.replace(/[\u0000-\u001f\u007f]/g, "").trim().slice(0, 60) : "";
  const codigo = typeof cf.regionCode === "string" ? cf.regionCode.replace(/[^A-Za-z0-9]/g, "").slice(0, 8) : "";
  return { pais: country, estado, codigo };
}

async function ping(request, env) {
  if (request.method !== "POST") return reply(405, { ok: false, error: "use POST" });
  if (!env.APP_KEY || request.headers.get("x-tlender-key") !== env.APP_KEY)
    return reply(403, { ok: false, error: "forbidden" });
  if (!env.USO) return reply(503, { ok: false, error: "no storage" });
  const len = parseInt(request.headers.get("content-length") || "0", 10);
  if (len > 1024) return reply(413, { ok: false, error: "too large" });
  const text = await request.text();
  if (text.length > 1024) return reply(413, { ok: false, error: "too large" });
  let p;
  try { p = JSON.parse(text); } catch (e) { return reply(400, { ok: false, error: "bad json" }); }
  if (!p || typeof p !== "object") return reply(400, { ok: false, error: "bad json" });
  const uuid = typeof p.uuid === "string" ? p.uuid.toLowerCase() : "";
  if (!UUID_V4.test(uuid)) return reply(400, { ok: false, error: "bad uuid" });
  if (!USO_PRODUTOS.includes(p.produto)) return reply(400, { ok: false, error: "bad produto" });
  if (!USO_PLATAFORMAS.includes(p.plataforma)) return reply(400, { ok: false, error: "bad plataforma" });
  if (typeof p.versao !== "string" || !VERSAO_RE.test(p.versao)) return reply(400, { ok: false, error: "bad versao" });
  if (!USO_EVENTOS.includes(p.evento)) return reply(400, { ok: false, error: "bad evento" });
  const w = usoLocal(request.cf);
  const now = Date.now();
  // Upsert: o WHERE do UPDATE descarta o ping que chega antes de 60 s do último (nada é escrito).
  await env.USO.prepare(
    `INSERT INTO usuarios (uuid, produto, plataforma, versao, pais, estado, codigo_estado, primeiro, ultimo, pings)
     VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?8, 1)
     ON CONFLICT(uuid) DO UPDATE SET produto = excluded.produto, plataforma = excluded.plataforma,
       versao = excluded.versao, pais = excluded.pais, estado = excluded.estado,
       codigo_estado = excluded.codigo_estado, ultimo = excluded.ultimo, pings = usuarios.pings + 1
     WHERE excluded.ultimo - usuarios.ultimo >= ?9`
  ).bind(uuid, p.produto, p.plataforma, p.versao, w.pais, w.estado, w.codigo, now, PING_MIN_MS).run();
  return new Response(null, { status: 204 });
}

function statsTokenOk(request, env) {
  const h = request.headers.get("authorization") || "";
  const got = h.startsWith("Bearer ") ? h.slice(7).trim() : "";
  const want = env.STATS_TOKEN || "";
  if (!want || got.length !== want.length) return false;
  let diff = 0;
  for (let i = 0; i < want.length; i++) diff |= got.charCodeAt(i) ^ want.charCodeAt(i);
  return diff === 0;
}

async function stats(request, env, url) {
  if (request.method !== "GET") return reply(405, { ok: false, error: "use GET" });
  if (!statsTokenOk(request, env)) return reply(401, { ok: false, error: "unauthorized" });
  if (!env.USO) return reply(503, { ok: false, error: "no storage" });
  const produto = url.searchParams.get("produto");
  if (produto && !USO_PRODUTOS.includes(produto)) return reply(400, { ok: false, error: "bad produto" });
  const now = Date.now();
  const on = now - ONLINE_MS;
  const f = produto ? " WHERE produto = ?2" : "";
  const st = (sql, ...extra) => env.USO.prepare(sql).bind(...extra, ...(produto ? [produto] : []));
  const fx = produto ? " WHERE produto = ?4" : "";
  const [tot, prod, loc, ver] = await env.USO.batch([
    st(`SELECT COUNT(*) AS total, COALESCE(SUM(ultimo >= ?1), 0) AS online, COALESCE(SUM(ultimo >= ?2), 0) AS a24,
        COALESCE(SUM(ultimo >= ?3), 0) AS a7 FROM usuarios${fx}`, on, now - 86400000, now - 7 * 86400000),
    st(`SELECT produto, COUNT(*) AS total, SUM(ultimo >= ?1) AS online FROM usuarios${f} GROUP BY produto`, on),
    st(`SELECT pais, estado, codigo_estado, COUNT(*) AS total, SUM(ultimo >= ?1) AS online FROM usuarios${f}
        GROUP BY pais, estado, codigo_estado ORDER BY total DESC, pais, estado LIMIT 1000`, on),
    env.USO.prepare(`SELECT produto, versao, COUNT(*) AS total FROM usuarios${produto ? " WHERE produto = ?1" : ""}
        GROUP BY produto, versao ORDER BY produto, total DESC LIMIT 1000`).bind(...(produto ? [produto] : [])),
  ]);
  const t = tot.results[0] || {};
  const porProduto = {};
  for (const r of prod.results) porProduto[r.produto] = { total: r.total, online: r.online || 0 };
  return new Response(JSON.stringify({
    gerado_em: new Date(now).toISOString(),
    total: t.total || 0,
    online: t.online || 0,
    ativos_24h: t.a24 || 0,
    ativos_7d: t.a7 || 0,
    por_produto: porProduto,
    por_local: loc.results.map((r) => ({ pais: r.pais, estado: r.estado, codigo_estado: r.codigo_estado,
      total: r.total, online: r.online || 0 })),
    por_versao: ver.results.map((r) => ({ produto: r.produto, versao: r.versao, total: r.total })),
  }), { status: 200, headers: { "content-type": "application/json", "cache-control": "no-store" } });
}

// GET /releases?repo=<dono/repo>: the release list the apps' updater reads (GitHub's /repos/<repo>/releases?per_page=100,
// the same JSON). GitHub gives 60 requests an hour per address without a token, shared by every program on the same
// internet; here the Worker's token asks (5000 an hour) and the answer is kept 5 minutes for everyone. Only the
// releases repositories below; the apps fall back to the API and to the public feed when this fails.
const RELEASE_REPOS = new Set([
  "nathanlourencopeixoto/tlender-releases", "nathanlourencopeixoto/tlender-mobile-releases",
  "nathanlourencopeixoto/realengine-releases",
  "nathan3danimator/tlender-releases", "nathan3danimator/tlender-mobile-releases", "nathan3danimator/realengine-releases",
]);
const RELEASES_TTL = 300;

async function releases(request, env, url, ctx) {
  if (request.method !== "GET") return reply(405, { ok: false, error: "use GET" });
  const repo = (url.searchParams.get("repo") || "").toLowerCase();
  if (!RELEASE_REPOS.has(repo)) return reply(404, { ok: false, error: "unknown repository" });
  const cache = caches.default;
  const key = new Request(`https://tlender-relay.cache/releases/${repo}`);
  const hit = await cache.match(key);
  if (hit) return hit;
  const r = await fetch(`https://api.github.com/repos/${repo}/releases?per_page=100`, {
    headers: {
      ...(env.GITHUB_TOKEN ? { authorization: `Bearer ${env.GITHUB_TOKEN}` } : {}),
      accept: "application/vnd.github+json",
      "x-github-api-version": "2022-11-28",
      "user-agent": "tlender-report-relay",
    },
  });
  const body = await r.text();
  const res = new Response(body, {
    status: r.status,
    headers: { "content-type": "application/json; charset=utf-8", "cache-control": `public, max-age=${RELEASES_TTL}` },
  });
  if (r.status === 200) ctx.waitUntil(cache.put(key, res.clone()));
  return res;
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    if (url.pathname === "/releases") return releases(request, env, url, ctx);
    if (url.pathname === "/ping") return ping(request, env);
    if (url.pathname === "/stats") return stats(request, env, url);
    if (url.pathname !== "/report") return reply(404, { ok: false, error: "not found" });
    if (request.method !== "POST") return reply(405, { ok: false, error: "use POST" });
    if (!env.APP_KEY || request.headers.get("x-tlender-key") !== env.APP_KEY)
      return reply(403, { ok: false, error: "forbidden" });
    const len = parseInt(request.headers.get("content-length") || "0", 10);
    if (len > MAX_TOTAL * 1.4 + MAX_BODY) return reply(413, { ok: false, error: "too large" });
    if (await rateLimited(env, request.headers.get("cf-connecting-ip")))
      return reply(429, { ok: false, error: "too many reports, try later" });

    let req;
    try { req = await request.json(); } catch (e) { return reply(400, { ok: false, error: "bad json" }); }
    const folder = KINDS[req.kind];
    if (!folder) return reply(400, { ok: false, error: "bad kind" });

    const title = clean(req.title, 120).replace(/\s+/g, " ").trim() || req.kind;
    const body = clean(req.body, MAX_BODY);
    const version = clean(req.version, 24).replace(/\s+/g, "");
    const name = clean(req.name, 60).replace(/\s+/g, " ").trim();
    const files = Array.isArray(req.files) ? req.files : [];
    if (files.length > MAX_FILES) return reply(400, { ok: false, error: "too many files" });

    const now = new Date();
    const stamp = now.toISOString().replace(/[:T]/g, "-").slice(0, 19);
    const rand = bytesToB64(crypto.getRandomValues(new Uint8Array(3))).replace(/[^A-Za-z0-9]/g, "x");
    const id = `${stamp}_${slug(title)}_${rand}`;
    const product = PRODUCTS[req.produto] || null; // unknown or missing: the Tlender
    const dir = `${product ? product.prefix : ""}${folder}/${id}`;

    const out = [];
    let total = 0;
    const header = `# ${title}\n\n` + (product ? `- Produto: ${product.name}\n` : "") +
      `- Tipo: ${req.kind}\n- Versão: ${version || "?"}\n` +
      (name ? `- Enviado por: ${name}\n` : "") + originLines(request.cf) + `- Recebido: ${now.toISOString()}\n\n`;
    for (const f of files) {
      if (!f || typeof f.name !== "string" || typeof f.data !== "string") continue;
      if (!FILE_RE.test(f.name) || !EXT_OK.test(f.name) || f.name === "report.md")
        return reply(400, { ok: false, error: `bad file name ${f.name}` });
      let bytes;
      try { bytes = b64ToBytes(f.data); } catch (e) { return reply(400, { ok: false, error: "bad base64" }); }
      if (bytes.length > MAX_FILE) return reply(413, { ok: false, error: `${f.name} too large` });
      total += bytes.length;
      if (total > MAX_TOTAL) return reply(413, { ok: false, error: "too large" });
      out.push({ path: `${dir}/${f.name}`, b64: bytesToB64(bytes) });
    }
    out.push({ path: `${dir}/report.md`, b64: bytesToB64(new TextEncoder().encode(header + body)) });

    try {
      await commitFiles(env, out, `${req.kind}: ${title}`);
      const list = out.slice(0, -1).map((f) => `- \`${f.path}\``).join("\n");
      const issue = await gh(env, "POST", "/issues", {
        title: product ? `[${product.name}] [${req.kind}] ${title}` : `[${req.kind}] ${title}`,
        body: header + `Pasta: \`${dir}\`\n` + (list ? `\nArquivos:\n${list}\n` : "") + "\n---\n\n" +
          (body.length > 60000 ? body.slice(0, 60000) + "\n\n[texto inteiro em report.md]" : body),
        labels: product ? [req.kind, product.label] : [req.kind],
      });
      if (issue.status !== 201) throw new Error(`issue ${issue.status}`);
    } catch (e) {
      return reply(502, { ok: false, error: "github: " + e.message });
    }
    return reply(200, { ok: true, id });
  },
};
