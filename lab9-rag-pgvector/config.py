import os

# Reads DB credentials from environment variables, falling back to local
# defaults for development. Set these in your shell (or a .env file loaded
# separately) rather than hardcoding real credentials here.
PGDATABASE = os.environ.get("PGDATABASE", "imdb_rag")
PGUSER = os.environ.get("PGUSER", "postgres")
PGPASSWORD = os.environ.get("PGPASSWORD", "")
PGHOST = os.environ.get("PGHOST", "localhost")
