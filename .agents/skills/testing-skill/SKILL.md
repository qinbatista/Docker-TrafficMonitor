---
name: testing-skill
description: Test the collector and API in isolation without touching a production database.
---

# Traffic monitor verification

- Run `python3 -B tests/integration.py IMAGE` with Docker and Python 3.9+. This integration test owns the API, authentication, filtering, ordering, deduplication and persistence checks. It uses disposable, labeled volumes and a random loopback port.
- On macOS build the native collector and run `python3 -B tests/collector.py PATH_TO_BINARY` for a bounded send/receive check over a private loopback socket. Production collection excludes loopback by default.
- Run `python3 -B tests/shortcut.py` before signing. Check file and response guards, UTF-8 output and key isolation. Check the default PNG path from the URL response to a single Quick Look preview. For the optional text mode, check the Show Result token and reject previews. Verify the installed version independently of the file in iCloud Drive. Exercise a real phone separately when available. A request from the server cannot verify an external network or a phone dialog.
- Test the monthly read key separately from ingestion. Check merged TCP and UDP ports, ordering, pagination, totals and persistence. Validate the PNG signature, CRCs, dimensions, upload and download colors, a consistent device total across pages, compact ranked rows, empty results, the ten-row default, the 32-row limit and read-key isolation. Verify that the signed shortcut reads a key from the Shortcuts folder and displays only the requested report. Keep the private origin and credentials outside Git.
- For a mobile deployment, check the selected listener for conflicts on both address families and both transports. Compare the HTTPS response to local rows at the same cutoff. Test that other paths stay private.
- Exercise live GETs after deployment. Keep test data and local credentials out of runtime volumes and source control.

Run `python3 -B tests/store_copy.py` with TMPDIR set to private task scratch. Check WAL consistency, rejected overwrites and restored sample counts. Build macos/forward.cpp with C++20, reject wildcard or mapped IPv6 overrides and test a valid dedicated address. The direct mobile overlay must leave port 8080 private.
