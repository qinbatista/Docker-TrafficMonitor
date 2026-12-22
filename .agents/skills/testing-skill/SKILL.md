---
name: testing-skill
description: Test the collector and API in isolation without touching a production database.
---

# Traffic monitor verification

- Run `python3 -B tests/integration.py IMAGE` with Docker and Python 3.9+. This integration test owns the API, authentication, filtering, ordering, deduplication and persistence checks. It uses disposable, labeled volumes and a random loopback port.
- On macOS build the native collector and run `python3 -B tests/collector.py PATH_TO_BINARY` for a bounded send/receive check over a private loopback socket. Production collection excludes loopback by default.
- Exercise live GETs after deployment. Keep test data and local credentials out of runtime volumes and source control.
