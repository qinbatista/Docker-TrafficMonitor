# Structure

Keep host sampling independent of storage. The only input contract is the ordered batch documented in the [README](../../../README.md). Keep SQLite ownership in the service. A serving process must never need the Docker socket or elevated network privileges.
