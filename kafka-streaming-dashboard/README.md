# Kafka Stock Market Dashboard

A streaming pipeline built on Apache Kafka: a producer simulates live stock prices, a consumer computes rolling statistics per stock, and a dashboard visualizes both in real time.

## Architecture

```
producer.js → Kafka [stock_data] → consumer.js → Kafka [<stock>_stats] → dashboard-server.js → WebSocket → dashboard.js (chart.js)
```

**Stocks:** Google, Microsoft, Apple, Meta. **Topics:** `stock_data` (raw price ticks) and `google_stats`/`microsoft_stats`/`apple_stats`/`meta_stats` (per-stock rolling stats).

## What was implemented

- **`backend/producer.js`** — random-walk price simulator: every `TIME_INTERVAL_MS`, jitters a random stock's price by `±JUMP_SIZE` and publishes `{ stock, price }` to `stock_data`.
- **`backend/consumer.js`** — buffers incoming ticks per stock, and every `CONSUMER_INTERVAL_MS` computes `{ low, high, mean, opening, closing, mar }` (MAR = mean absolute return between consecutive ticks) and republishes to `<stock>_stats`.
- **`frontend/dashboard.js`** — `updateMovingAvgChart()`, which keeps a rolling window of stats and redraws the moving-average line chart.

`backend/dashboard-server.js` (Express + WebSocket bridge) and `frontend/index.html` (chart.js dashboard page + candlestick chart) were provided as scaffolding, not written from scratch.

## Running it

```bash
# 1. Start Kafka (requires Docker)
docker-compose up -d

# 2. Install dependencies
cd backend && npm install

# 3. Start the dashboard server
node dashboard-server.js
# visit http://localhost:3000

# 4. In separate terminals, start the pipeline
node producer.js
node consumer.js
```

`config.js` holds the shared configuration (broker address, initial prices, jump sizes, intervals) used by both `producer.js` and `consumer.js`.
