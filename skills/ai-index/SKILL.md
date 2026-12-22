---
name: ai-index
description: Route changes to the native collector, SQLite API, deployment and their verification.
---

# Device traffic monitor index

Use [index.json](index.json) for source anchors. Read [repository boundaries](rules/repository.md), [structure](rules/structure.md) and [verification](rules/verification.md) as applicable. Keep [Cache](cache/README.md) temporary.

- [Host sensor](modules/collector.md) owns sampling and delivery.
- [Service](modules/api.md) owns counter validation, storage and queries.
- [Deployment](modules/operations.md) owns image builds, login and monitoring checks.
