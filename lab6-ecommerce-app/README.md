# Lab 6 — Full-Stack E-Commerce App

A two-part app: an Express/PostgreSQL REST API (`backend/`) and a React Native (Expo) mobile client (`frontend/`) for browsing products, managing a cart, and checking out.

## Backend (`backend/`)

Express API on port 4000, session-based auth (bcrypt-hashed passwords), all cart/order mutations wrapped in transactions.

**Schema (`DDL.sql`)**: `Users`, `Products`, `Orders`, `OrderItems`, `Cart`, `OrderAddress` — all FKs cascade on delete.

**Endpoints**: `POST /signup`, `POST /login`, `GET /isLoggedIn`, `POST /logout`, `GET /list-products`, `POST /add-to-cart`, `GET /display-cart`, `POST /remove-from-cart`, `POST /update-cart`, `POST /place-order`, `GET /order-confirmation`.

```bash
cd backend
npm install
createdb ecommerce
psql -d ecommerce -f DDL.sql
psql -d ecommerce -f data.sql
cp .env.example .env   # fill in PGUSER/PGPASSWORD/etc., then `source .env`
node app.js
```

The server prints both a `localhost` URL and a LAN ("On Your Network") URL on startup — you need the LAN one for the Expo app on a physical device/emulator.

## Frontend (`frontend/`)

Expo Router app: `(auth)/login` & `(auth)/signup`, `(tabs)/index` (home), `(tabs)/products`, `(tabs)/cart`, and `checkout.tsx`, backed by `context/AuthContext.tsx` and `utils/api.ts`.

```bash
cd frontend
npm install
npx expo start
```

Before running, edit `config.ts` and set `API_URL` to your backend's LAN address (printed by the backend on startup) — `localhost` does not work from an Android emulator or physical device.
