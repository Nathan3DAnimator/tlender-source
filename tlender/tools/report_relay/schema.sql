-- Uso anônimo (POST /ping): um registro por instalação (UUID v4 aleatório gerado no aparelho), sem IP.
CREATE TABLE IF NOT EXISTS usuarios (
  uuid          TEXT PRIMARY KEY,
  produto       TEXT NOT NULL,
  plataforma    TEXT NOT NULL,
  versao        TEXT NOT NULL,
  pais          TEXT NOT NULL DEFAULT '',
  estado        TEXT NOT NULL DEFAULT '',
  codigo_estado TEXT NOT NULL DEFAULT '',
  primeiro      INTEGER NOT NULL,
  ultimo        INTEGER NOT NULL,
  pings         INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX IF NOT EXISTS usuarios_ultimo ON usuarios(ultimo);
CREATE INDEX IF NOT EXISTS usuarios_produto ON usuarios(produto, ultimo);
