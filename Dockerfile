ARG BUILD_IMAGE=alpine:3.22@sha256:49340b346798875b5592e5d420241f2f9cfba5f47e62ebb1446a1b34734e898f
ARG COMPILER=native
FROM ${BUILD_IMAGE} AS native
RUN apk add --no-cache g++ musl-dev sqlite-dev sqlite-static zlib-static
FROM --platform=$BUILDPLATFORM debian:bookworm-slim@sha256:8fc23199a66929a35c183c2592c022cd5a99f07fd512fc0e1b9cee4b7329fe2c AS cross-amd64
RUN dpkg --add-architecture amd64 && apt-get update && apt-get install -y --no-install-recommends \
    g++-x86-64-linux-gnu libsqlite3-dev:amd64 zlib1g-dev:amd64 && rm -rf /var/lib/apt/lists/*
ENV CXX=x86_64-linux-gnu-g++

FROM ${COMPILER} AS build
WORKDIR /src
ADD --checksum=sha256:f80415b523826eba32ce12cbcea998e90b0af70074216335baa1b61c677e5ed6 https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.72.0/httplib.h httplib.h
COPY src/api.cpp src/store.hpp src/month.hpp src/NOTICE ./
RUN ${CXX:-g++} -std=c++20 -O3 -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections \
    -static -s -Wl,--gc-sections api.cpp -lsqlite3 -lz -lpthread -lm -o /monitor

FROM scratch
LABEL org.opencontainers.image.source="https://github.com/qinbatista/Docker-TrafficMonitor"
COPY --from=build /monitor /monitor
COPY --from=build /src/NOTICE /NOTICE
USER 65532:65532
EXPOSE 8080
HEALTHCHECK --interval=20s --timeout=4s --start-period=10s --retries=3 CMD ["/monitor","--check"]
ENTRYPOINT ["/monitor"]
