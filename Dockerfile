FROM debian:bookworm-slim AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    g++ libcurl4-openssl-dev libssl-dev nlohmann-json3-dev ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY cloud_keeper_standalone.cpp .
RUN g++ -std=c++17 -O2 -Wall -Wextra cloud_keeper_standalone.cpp -o /cloud_keeper -lcurl -lssl -lcrypto -pthread

FROM debian:bookworm-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
    libcurl4 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd -m -u 1000 appuser

USER appuser
WORKDIR /home/appuser
COPY --from=builder /cloud_keeper /home/appuser/cloud_keeper

ENV PORT=7860
ENV MW_TARGET_PER_MAP=10
ENV MW_PRESET_KEY=both_main
ENV MW_MAX_PLAYER=6
ENV MW_SELF_UIN=1320892358

EXPOSE 7860
CMD ["/home/appuser/cloud_keeper"]
