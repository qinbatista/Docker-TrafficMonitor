# Docker Traffic Monitor

A local JSON API for live device bandwidth and historical traffic by interface, transport protocol and local port. A C++20 process on macOS reads operating system counters once per second. A C++20 service in Docker stores the measurements in SQLite. There is no web UI.

The GitHub repository is `Docker-TrafficMonitor`. The running container is `TrafficMonitor`.

## Start on a Mac

Use Xcode Command Line Tools, a running local Docker engine and Compose. The Mac collector must run on the host because the Linux VM has a separate network stack. The API image works on ARM64 and AMD64. Other systems can submit the same counter format with their own sensor.

1. Clone this repository and open it in a terminal. Set the absolute storage directory to a location shared with Docker. To store data on an external volume, verify the volume is mounted before creating the directory. Keep the volume connected while the service is running.

```sh
export TRAFFIC_STORAGE="$HOME/TrafficMonitor"
umask 077
mkdir -p "$TRAFFIC_STORAGE/db"
test -s "$TRAFFIC_STORAGE/ingest.key" || openssl rand -hex 32 > "$TRAFFIC_STORAGE/ingest.key"
```

2. Build the service locally, or load the matching image from [GitHub Releases](https://github.com/qinbatista/Docker-TrafficMonitor/releases) using `docker load -i FILE.tar.gz`. The ARM64 archive uses `traffic-monitor:1.2.1`. After loading the AMD64 archive, set `export TRAFFIC_IMAGE=traffic-monitor:1.2.1-amd64`. The Docker engine user must be able to write the database directory and read the key. Compose defaults to UID and GID 65532. Set `TRAFFIC_UID` and `TRAFFIC_GID` if the shared filesystem requires a different user.

```sh
make api          # skip when using the release archive
docker compose up -d --no-build
make collector
./macos/start-agent.sh "$PWD/build/collector"
curl -fsS http://127.0.0.1:19791/health
```

3. Wait for `fresh` to become true. To run in the foreground instead of registering a login agent, use `build/collector 19791 "$TRAFFIC_STORAGE/ingest.key"`. Optional trailing arguments select interfaces. By default the collector selects numbered en interfaces. It ignores loopback and virtual tunnels so local relays and tunneled traffic are not added twice. For a different API port export `TRAFFIC_PORT` before starting both components.

The login agent installs the binary and a private copy of the ingestion key under `~/Library/Application Support/TrafficMonitor`. It starts at login. Docker restarts the service with its engine. The service uses only the configured bind mounts and requires an existing database directory and key. Stop both components before ejecting a disk or copying a live SQLite database. Preserve the database and its WAL together.

## Read data

All reads use GET. The default listener is local to this computer. It has no user login. Keep it on loopback. Local processes can read aggregate counters. The intake route requires a private key. No packet contents, connection addresses, process identifiers or credentials are stored in the traffic tables.

```sh
api=http://127.0.0.1:19791
curl -fsS "$api/health"
curl -fsS "$api/v1/live"
curl -fsS "$api/v1/live?scope=port&limit=50"
curl -fsS "$api/v1/live?scope=interface"
curl -fsS "$api/v1/traffic?scope=port&protocol=udp"
curl -fsS "$api/v1/traffic?bucket=day"
curl -fsS "$api/v1/traffic?bucket=second&from=$(($(date +%s)-60))"
```

| Parameter | Values and effects |
| --- | --- |
| `scope` | `device` sums physical interface counters. `interface` separates them. `port` groups socket bytes by interface, protocol and local port. |
| `interface` | Exact interface name. |
| `port` | A local port between 1 and 65535. Implies port scope. |
| `protocol` | `tcp` or `udp`. Implies port scope. |
| `bucket` | History only. Use `total` (default), `second`, `minute`, `hour` or `day`. Buckets begin at UTC boundaries. |
| `from`, `to` | History only. Inclusive start and exclusive end in Unix seconds. Queries beyond the last hour use whole minutes and report the effective bounds. |
| `limit`, `offset` | Default 200 rows, maximum 5000 per page. Repeat with `next_offset` until it is null. Use a fixed end for stable history pagination. |

`rx_bytes` means received by the device, `tx_bytes` means sent, and `total_bytes` is their sum. Live rows cover the most recent sample and include bytes per second based on the measured interval. History returns bytes. Results sort by newest bucket and then largest byte sum. A silent port may have no live row. Check `fresh`, `last_at`, `sample_count` and `gaps` to distinguish inactivity from a stalled sensor. The health endpoint tests database access. Freshness has a six-second tolerance.

The database keeps one hour of second-level samples, plus minute aggregates and cumulative counters from the first successful sample. Historical data never includes bytes from before the monitor started. The startup sample establishes the baseline. Interface totals include protocol overhead and LAN transfers. Socket counters measure application traffic from the host perspective. Short-lived or unclassified sockets can be missed. Do not add these two views or subtract them to estimate another service. A local port may be ephemeral, shared by several services or reused.

## Monthly report on iPhone

The optional `GET /v1/month` route returns the current calendar month through the latest committed sample. Each port combines local TCP and UDP traffic across interfaces. All formats sort by raw upload plus download bytes, largest first, then ascending port number for ties. Every request reads the latest committed counters. The default page has ten entries and starts at offset zero.

| Format | Example request | Maximum entries | Result |
| --- | --- | ---: | --- |
| PNG | `/v1/month?format=png&limit=10` | 32 | A compact mobile table with the device total and ranked ports |
| Text | `/v1/month?format=text&limit=10` | 1,000 | UTF-8 table for a text dialog |
| JSON (default) | `/v1/month?limit=10&offset=0` | 1,000 | Exact byte counts, `ports`, `port_count`, `next_offset` and the text `summary` |

The PNG title shows the port count and flags missing, delayed or interrupted samples. A highlighted device row shows upload in green, download in blue and the combined total. Each port follows in rank order, with a decimal SI unit beside each value. The text table uses a common unit per section and shows positive fractions below one unit as `<1`. Use `offset` to request the next group of ports.

The C++ service renders each PNG in memory. The default ten rows fit in 1170 by 762 pixels. A full 32-row page is 1170 by 1950 pixels. The image ends at the last row. The build extracts only the required glyphs from Noto Sans CJK and Liberation Sans. The runtime contains the service and notices. It never writes report images to the database or to a file. Failed image requests return JSON with an HTTP error status.

The device total comes from interface counters. The port ranking uses separate socket counters. The text summary shows the observed interval and reports stale collection. A first installation partway through the month covers only the time since sampling began.

### Enable the read route

Generate a dedicated read key outside the repository. Keep the intake key on the host.

```sh
umask 077
test -s "$TRAFFIC_STORAGE/summary.key" || openssl rand -hex 32 | tr -d '\n' > "$TRAFFIC_STORAGE/summary.key"
```

Add this service override to a private Compose file. Use UTC or set `TZ` to a POSIX time zone rule for local month boundaries. Use both Compose files for subsequent operations. The default deployment has no monthly route.

```yaml
services:
  TrafficMonitor:
    environment:
      TZ: UTC0
    volumes:
      - type: bind
        source: ${TRAFFIC_STORAGE}/summary.key
        target: /run/secrets/monthly
        read_only: true
        bind:
          create_host_path: false
```

```sh
docker compose -f compose.yaml -f private/mobile.yaml up -d --no-build
printf 'Authorization: Bearer %s\n' "$(cat "$TRAFFIC_STORAGE/summary.key")" |
  curl -fsS -H @- 'http://127.0.0.1:19791/v1/month?limit=10'
```

### Add the shortcut

1. Configure a trusted HTTPS gateway for the exact method and path `GET /v1/month`. Forward the authorization header and query string, set the upstream Host header to `localhost` and reject all other routes. Keep the API on loopback and disable caching. Verify unauthenticated access returns 401. Confirm that the gateway rejects the intake and general query routes.
2. If the gateway is bound to loopback inside a VM port mapping, `make forward` builds an optional macOS TCP relay. Use `build/forward LISTEN_PORT LOCAL_TLS_PORT` only with the restricted TLS gateway as its target. Check for existing TCP and UDP allocations on IPv4 and IPv6 before choosing a port. The relay binds one exclusive dual-stack TCP socket and exits on a conflict.
3. In iCloud Drive, create `Shortcuts/TrafficMonitor`. Store the 64 lowercase hexadecimal characters of the read key there as `api-key.txt` with no trailing newline. Keep that folder private. The shortcut reads this file when run.
4. On macOS, pass an empty temporary work directory and a private output directory to the generator. Replace the example HTTPS origin with the gateway origin. Open the signed file named **本月流量.shortcut** and add it to Shortcuts. The workflow contains the origin and file reference. Keep the generated files out of Git.

```sh
python3 -B macos/shortcut.py https://example.com --limit 10 --work "$WORK" --output "$OUTPUT"
```

With [iCloud sync](https://support.apple.com/guide/shortcuts-mac/apdb3a4240b0/mac) enabled on both devices, run **本月流量** on iPhone. The first run may ask for permission to read the file and connect to the gateway. For upgrades, import the new signed file and choose Replace. Copying a signed file to iCloud Drive alone leaves the previous library entry installed. Quick Look displays the PNG response directly inside Shortcuts. It does not require a saved report or a file picker. To generate the optional text dialog, pass `--text` to the generator. A missing key or an empty reply stops the shortcut with a message. If the phone cannot connect, open the monthly URL in Safari without credentials. A 401 response confirms the phone can reach the gateway. Never place credentials in the URL. To rotate the read key, update both copies and recreate the API container with the private override.

## Ingest counters

One producer sends a text body to `POST /internal/sample` with a bearer token matching the private key file (64 lowercase hex characters). The first line contains the Unix second and measured interval in milliseconds. Subsequent lines contain `interface protocol local_port received_bytes sent_bytes` as nonnegative **deltas**. Use protocol and port zero for each interface total. TCP uses protocol 6 and UDP uses 17. Every port row requires its interface row. Send one row per unique key. The service accepts one ordered batch per second and acknowledges a repeated or older timestamp without counting it again. The collector retries transient failures from a bounded in-memory queue for up to 570 seconds or 16 MiB. Longer outages and collector restarts can leave gaps.

The macOS collector reads 64-bit interface counters and resolves the system NetworkStatistics framework at runtime. This is a private macOS API and can change in OS updates. Check the [counter integration tests](.agents/skills/testing-skill/SKILL.md) after updates. The image uses [cpp-httplib](https://github.com/yhirose/cpp-httplib) with its [MIT notice](src/NOTICE) and SQLite. Background on the [macOS statistics API](https://www.greatone.tech/blog/macos-per-process-network-stats/).

## Stop

```sh
label=io.github.qinbatista.traffic-monitor
launchctl bootout "gui/$(id -u)/$label"
docker compose down
```

The agent registration stays in `~/Library/LaunchAgents` for the next login. Remove that specific plist after bootout to disable automatic startup. Keep the storage directory for future sessions. For upgrades, stop the agent and service first and keep the existing key and database.
