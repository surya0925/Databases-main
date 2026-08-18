# Lab 7 — PySpark Analytics

Two PySpark exercises in distributed data processing (map/reduce style).

## `q1.py` — Movie co-occurrence pairs

Reads `movies.txt` (one line per "basket" — comma-separated movie titles that appeared together), generates every unique pair of movies per line, counts how often each pair co-occurs across all lines with `reduceByKey`, and prints the top 5 most frequent pairs.

```bash
python q1.py movies.txt
# or: spark-submit q1.py movies.txt
```

## `q2.py` — Transaction fraud flagging

Reads `transactions.csv` (`txn_id, user_id, merchant, amount, city, timestamp, status`) into a Spark DataFrame, finds the user(s) with the maximum transaction count, then flags up to 10 "suspicious" users: anyone with more than 5000 transactions, more than 10 distinct cities, or more than 50 failed transactions.

```bash
python q2.py transactions.csv
# or: spark-submit q2.py transactions.csv
```

## Requirements

```bash
pip install pyspark
```
