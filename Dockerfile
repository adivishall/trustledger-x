# TrustLedger X — hosted demo image (Render, Fly.io, any Docker host).
#
# One container serves the API and the dashboard on $PORT. On first start it
# creates a FRESH synthetic demo (new database, new keys) whose five passwords
# come from the host's secret settings; nothing from a developer's laptop is
# ever copied in (see .dockerignore). See docs/DEPLOY_RENDER.md.

# ---- 1. dashboard -------------------------------------------------------------
FROM node:22.12-bookworm-slim AS dashboard
WORKDIR /src/frontend
COPY frontend/package.json frontend/package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY frontend/ ./
RUN npm run build

# ---- 2. backend ---------------------------------------------------------------
FROM debian:bookworm-slim AS backend
RUN apt-get update \
 && apt-get install -y --no-install-recommends cmake make g++ libssl-dev libsqlite3-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY backend/ backend/
# -j2 keeps memory use within small build machines.
RUN cmake -S backend -B backend/build -DCMAKE_BUILD_TYPE=Release \
 && cmake --build backend/build -j2 --target tetl-server tlx tlx-verify

# ---- 3. runtime ---------------------------------------------------------------
FROM debian:bookworm-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends libssl3 libsqlite3-0 ca-certificates curl \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --uid 10001 --home-dir /app --shell /usr/sbin/nologin tlx \
 && mkdir -p /data \
 && chown tlx:tlx /data \
 && chmod 700 /data
COPY --from=backend /src/backend/build/tetl-server /src/backend/build/tlx /src/backend/build/tlx-verify /app/bin/
COPY --from=dashboard /src/frontend/dist /app/dashboard
COPY deploy/docker-entrypoint.sh /app/entrypoint.sh
RUN chmod 755 /app/entrypoint.sh /app/bin/*

USER tlx
WORKDIR /data
ENV TLX_DATA_DIR=/data/tlx \
    TLX_STATIC_DIR=/app/dashboard \
    TLX_BIND_ADDRESS=0.0.0.0 \
    PORT=8080
EXPOSE 8080
HEALTHCHECK --interval=30s --timeout=5s --start-period=60s \
  CMD curl -fsS "http://127.0.0.1:${PORT}/api/v2/health" > /dev/null || exit 1
ENTRYPOINT ["/app/entrypoint.sh"]
