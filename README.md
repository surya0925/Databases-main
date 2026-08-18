# Databases Lab — Portfolio

Lab exercises, assignments, and a course project from a Database Systems course (Semester 6, IIT Bombay), roll no. **23B0983**. Several labs were done in pairs/groups — noted per folder below.

Each folder is self-contained with its own `README.md` covering what it does and how to run it.

| Folder | Topic | Stack |
|---|---|---|
| [`lab1-sql-fundamentals`](./lab1-sql-fundamentals) | Relational schema design — e-commerce & university databases | PostgreSQL |
| [`jdbc-python-db-shell`](./jdbc-python-db-shell) | DB introspection shell (schema/FK graph/topo-sort) + a calendar/events app | Python, psycopg2 |
| [`A4-course-portal`](./A4-course-portal) | Course registration portal — student/instructor dashboards, register/drop, credit caps | Node/Express, EJS, PostgreSQL |
| [`lab6-ecommerce-app`](./lab6-ecommerce-app) | Full-stack e-commerce app — auth, cart, checkout | Node/Express, PostgreSQL, React Native (Expo) |
| [`lab7-pyspark-analytics`](./lab7-pyspark-analytics) | Distributed analytics — movie co-occurrence counting, transaction fraud flagging | PySpark |
| [`kafka-streaming-dashboard`](./kafka-streaming-dashboard) | Real-time streaming pipeline — simulated stock prices → rolling stats → live dashboard | Node.js, Apache Kafka, chart.js |
| [`lab9-rag-pgvector`](./lab9-rag-pgvector) | Retrieval-Augmented Generation over a movie dataset | Python, PostgreSQL + pgvector, Ollama |
| [`lab10-query-optimization`](./lab10-query-optimization) | Query plan analysis with `EXPLAIN ANALYZE` — sequential vs. index vs. bitmap scans, join strategies | PostgreSQL |
| [`project-temporal-rtree`](./project-temporal-rtree) | Course project: custom PostgreSQL index access method for temporal-interval queries | C, PostgreSQL extension (PGXS) |

## Note on credentials

Every lab that talks to a database reads its connection details from environment variables (`.env.example` / `config.py` templates are provided) rather than hardcoding them — copy the example file, fill in your own local credentials, and you're set. No real passwords are committed to this repo.
# Databases-main
