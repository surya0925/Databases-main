# Lab 1 — SQL Fundamentals (DDL/DML)

Foundational schema-design and SQL exercise covering two independent relational databases.

## Contents

- `ecommerceSchema.sql` / `ecommerceData.sql` — an e-commerce database with `Customers`, `Categories`, `Suppliers`, `Products`, `Orders`, `OrderItems`, `Payments`, `Shipping`, and `Reviews`, wired together with primary/foreign keys and `CHECK` constraints (e.g. payment method, shipping status, review rating 1–5).
- `universitySchema.sql` / `universityData.sql` — the classic university schema (`classroom`, `department`, `course`, `instructor`, `section`, `teaches`, `student`, `takes`, `advisor`, `time_slot`, `prereq`) used to practice joins, aggregation, and constraint design.

## Running it

```bash
createdb lab1
psql -d lab1 -f ecommerceSchema.sql
psql -d lab1 -f ecommerceData.sql
psql -d lab1 -f universitySchema.sql
psql -d lab1 -f universityData.sql
```

Both schemas can live in the same database (their table names don't collide) or be split into two databases if you'd rather keep them isolated.
