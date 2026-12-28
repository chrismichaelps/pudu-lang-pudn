---
type: seam
capacity: CRITICAL
capacity_score: 8
lifecycle: CRITICAL
drift_score: 0
drift_status: HEALTHY
production_adapters: 1
change_freq_per_quarter: 2
tags: [seam, critical]
---

# Validation (seam)

## Classification

CRITICAL — single generic `HasValidator` trait and `Provider`/`Rules` seam isolating `PuduLangValidator` across all units and tests.

## Health

DRIFT 0 (HEALTHY). `Validator.validate` is called exclusively inside `Pudn.Core.Validation.Provider`.

## Referenced by

- [[seams/_MOC]]
- [[decisions/ADR-0003-fluent-validation-root]]
