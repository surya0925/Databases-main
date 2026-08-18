# JDBC / Python DB Shell

Two interactive REPL shells built on `psycopg2` that mirror what a JDBC metadata/console tool would do, driven entirely by hand-written SQL against PostgreSQL's `information_schema`.

## `23b0983_3a.py` — schema introspection shell (`PGShell`)

Connects to a database and lets you inspect its structure:

| Command | What it does |
|---|---|
| `\connect <host> <port> <db> <user> <password>` | Open a connection |
| `\d` | List all base tables |
| `\f` | List all foreign-key relationships as `(referencing_table, referenced_table)` pairs |
| `\s` | Print all tables in topological order by FK dependency, computed with a recursive CTE over `information_schema` |
| `\q` | Quit |

Run it with:

```bash
pip install psycopg2-binary tabulate parse
python 23b0983_3a.py
pgshell# \connect localhost 5432 mydb myuser mypassword
pgshell# \d
```

## `23b0983_3b.py` — calendar/events shell (`CalendarShell`)

A small events + invitations app over two tables (`events`, `invitations`, cascading on delete):

| Command | What it does |
|---|---|
| `connect <host> <port> <db> <user> <password>` | Open a connection |
| `ddl` | Create the `events`/`invitations` tables if they don't exist |
| `add <date> <start_time> <end_time> <title...>` | Add an event |
| `list all` / `list today` | List events |
| `delete <id>` | Delete an event |
| `invite <id> <email>` | Invite an email to an event |
| `drop <id> <email>` | Remove an invitation |
| `list invites` | List all invitations |
| `quit` | Quit |

```bash
python 23b0983_3b.py
calendar# connect localhost 5432 mydb myuser mypassword
calendar# ddl
calendar# add 2026-08-20 10:00 11:00 Databases Lecture
```

`test.sql` is a scratch schema matching `CalendarShell`'s events/invitations tables, used while testing the DDL by hand.
