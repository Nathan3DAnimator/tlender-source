# Relay de reports do Tlender e da Real Engine

O Tlender e a Real Engine mandam bug reports, crash reports e sugestões para um Cloudflare Worker (`worker.js`). O Worker grava os
arquivos numa pasta do repositório privado de reports (`bugs/`, `crashes/`, `suggestions/`) e abre uma issue com a
etiqueta do tipo. O token do GitHub fica só no Worker, restrito a esse repositório; o programa só conhece a URL do
Worker e uma chave de aplicativo (`X-Tlender-Key`), que filtra envios casuais mas não é segredo de verdade (está no
exe). O Worker limita tamanho, número de arquivos, tipos de arquivo e envios por IP (com o KV `RATE`).

O atualizador não passa pelo Worker: ele lê `https://api.github.com/repos/<dono>/tlender-releases/releases/latest`,
que é público e não precisa de token.

## Montar (uma vez)
1. **GitHub**: crie dois repositórios na sua conta:
   - `tlender-reports`, **privado**, marcando "Add a README" (o Worker precisa da branch `main`).
   - `tlender-releases`, **público**: só as Releases (o zip do pacote) ficam aqui; o código continua só no seu PC.
2. **Token restrito**: GitHub > Settings > Developer settings > Personal access tokens > **Fine-grained tokens** >
   Generate new token. Nome `tlender-relay`; Expiration: a maior (1 ano: anote para renovar); Repository access:
   **Only select repositories** > `tlender-reports`; Permissions > Repository permissions: **Contents: Read and
   write**, **Issues: Read and write** (Metadata: Read-only entra sozinho). Nada mais. Copie o token (`github_pat_...`).
3. **Cloudflare** (conta grátis em dash.cloudflare.com):
   - Workers & Pages > Create > **Create Worker** > nome `tlender-relay` > Deploy > **Edit code**: apague o exemplo,
     cole o `worker.js` inteiro > Deploy.
   - Storage & Databases > **KV** > Create namespace `tlender-rate`. No Worker: Settings > Bindings > Add > KV
     namespace: Variable name `RATE`, namespace `tlender-rate`.
   - No Worker: Settings > **Variables and Secrets** > Add:
     - `GITHUB_TOKEN` tipo **Secret**: o token do passo 2;
     - `APP_KEY` tipo **Secret**: a chave de aplicativo do Tlender;
     - `REPO` tipo Text: `<seu usuário>/tlender-reports`.
   - Deploy de novo. A URL fica `https://tlender-relay.<seu-subdomínio>.workers.dev`.
4. **Testar** (PowerShell):
   ```powershell
   Invoke-RestMethod -Method Post -Uri https://tlender-relay.<subdomínio>.workers.dev/report -Headers @{ "X-Tlender-Key" = "<APP_KEY>" } -ContentType "application/json" -Body '{"kind":"bug","title":"Teste do relay","body":"funciona","version":"0.08"}'
   ```
   Deve voltar `ok: True`, e o `tlender-reports` ganha a pasta `bugs/<data>_teste-do-relay_xxxx/` e uma issue.
5. **Ler os reports neste PC**: instale o GitHub CLI (`winget install GitHub.cli`) e rode `gh auth login` com a sua
   conta. Fica só nesta máquina: o programa nunca vê esse login.

## API
`POST /report`, cabeçalho `X-Tlender-Key`, corpo JSON:
`{ "kind": "bug"|"crash"|"suggestion", "title", "body" (markdown), "version", "name" (sugestões),
  "files": [ { "name": "imagem_01.png", "data": "<base64>" } ] }`.
Limites: texto 200 KB, até 8 arquivos, 3 MB cada, 8 MB no total; nomes `[A-Za-z0-9._-]`, extensões png, jpg, txt, md,
log, dmp, tlend, json; 12 envios por IP por hora. Resposta `{ "ok": true, "id": "<pasta>" }` ou `{ "ok": false,
"error": "..." }` com 400/403/413/429/502.

## Releases (`/releases`, 20/11/2026)
`GET /releases?repo=<dono/repo>`: a lista de releases do GitHub (`/repos/<repo>/releases?per_page=100`, o mesmo JSON) pelo
token do Worker e guardada 5 minutos no cache da Cloudflare para todos. Só os repositórios de releases do Tlender, do
Tlender Mobile e da Real Engine (`RELEASE_REPOS`); outro: 404. O atualizador dos apps usa isso primeiro
(`endpoints.ini [update] releases_relay`) e cai na API e no feed público quando falha.

## Real Engine (campo `produto`)
A Real Engine usa o mesmo Worker, a mesma `APP_KEY` e o mesmo repositório, mandando `"produto": "realengine"`. O
`worker.js` atual põe esses envios em `realengine/bugs/`, `realengine/crashes/`, `realengine/suggestions/`, com a
etiqueta `realengine` e o título `[Real Engine] [tipo] ...`, e aceita anexos `.rlevel`. Um Worker antigo (sem isso)
ignora o campo: os envios caem nas pastas do Tlender, e o visualizador os reconhece pela linha "- Produto: Real Engine"
que a Real Engine põe no começo do texto. Para atualizar: Workers & Pages > `tlender-relay` > Edit code > colar o
`worker.js` inteiro > Deploy (as variáveis e segredos continuam).

## Uso anônimo (`/ping` e `/stats`)
Só com a permissão do usuário (janela da primeira abertura, Preferências > Interface). Detalhes: `notas-dev/uso-anonimo.md`.
- `POST /ping`, cabeçalho `X-Tlender-Key`, corpo `{"uuid":"<v4>","produto":"tlender"|"tlender-mobile"|"realengine",
  "plataforma":"windows"|"android"|"linux"|"macos","versao":"0.25","evento":"open"|"heartbeat"}` → `204` (400 corpo
  inválido, 403 chave, 413 acima de 1 KB). País e estado da Cloudflare; o IP nunca é gravado. Um registro por UUID no D1
  `tlender-uso` (binding `USO`, `schema.sql`); pings com menos de 60 s do anterior não escrevem.
- `GET /stats[?produto=...]`, cabeçalho `Authorization: Bearer <STATS_TOKEN>` (segredo do Worker; o valor fica só em
  `%USERPROFILE%\.tlender-release\stats_token.txt`) → `{gerado_em, total, online, ativos_24h, ativos_7d, por_produto,
  por_local, por_versao}`; online = último ping há menos de 10 min.
- Montar de novo: `npx wrangler d1 create tlender-uso` (troque o id no `wrangler.toml`), `npx wrangler d1 execute
  tlender-uso --remote --file schema.sql`, `npx wrangler secret put STATS_TOKEN`, `npx wrangler deploy` (desta pasta).
