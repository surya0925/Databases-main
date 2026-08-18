# Lab 9 — RAG over Movies with pgvector

A Retrieval-Augmented Generation pipeline over the [IMDb Top 1000](https://www.kaggle.com/datasets/harshitshankhdhar/imdb-dataset-of-top-1000-movies-and-tv-shows) dataset, using [pgvector](https://github.com/pgvector/pgvector) for similarity search in PostgreSQL and a local [Ollama](https://ollama.com/) server for both embeddings and chat generation.

## How it works

1. **`model.py`** — loads `imdb_top_1000.csv` into an `imdb_staging` table (`embedding vector(576)` column included), then calls Ollama's `/api/embeddings` (model `smollm2:135m`) to embed each movie's `overview` text and stores the vector.
2. **`rag.py`** — given a user query, embeds it the same way, runs a pgvector k-NN search (`ORDER BY embedding <-> query_vector`) to retrieve the 5 most similar movie overviews, then feeds them as context into Ollama's `/api/chat` to generate a grounded answer.
3. **`experiments.py`** — benchmarks retrieval latency across the 4 pgvector distance operators (L2 `<->`, inner product `<#>`, L1 `<+>`, cosine `<=>`) with no index, an IVFFlat index, and an HNSW index. Full results and analysis are in [`results.pdf`](./results.pdf).

## Setup

Requires PostgreSQL with the `pgvector` extension installed ([installation instructions](https://github.com/pgvector/pgvector#installation)) and a local Ollama server running the `smollm2:135m` model.

```bash
pip install psycopg2-binary requests

ollama pull smollm2:135m
ollama serve

# set DB credentials (see config.py — reads from env vars, falls back to localhost defaults)
export PGDATABASE=imdb_rag PGUSER=postgres PGPASSWORD=yourpassword PGHOST=localhost

createdb imdb_rag
psql -d imdb_rag -c "CREATE EXTENSION vector;"

python model.py          # loads data + generates embeddings
python rag.py             # interactive query
python experiments.py     # benchmark
```
