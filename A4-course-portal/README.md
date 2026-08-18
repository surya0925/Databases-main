# A4 — Course Registration Portal

An Express + EJS + PostgreSQL web app for course registration, with session-based auth and separate student/instructor views.

## Features

- **Auth**: login/logout via `Users` (role is `student` or `instructor`).
- **Student**: dashboard showing registered vs. available courses and total credits registered; register for a course (checked against duplicate registration, slot clashes, and a 24-credit cap); drop a course.
- **Instructor**: dashboard of courses taught; per-course roster of enrolled students; manually add/remove a student from a course (add warns, but still allows, if it pushes the student over 24 credits).

## Schema (`DDL.sql`)

- `Users(user_id, username, password, role, full_name)`
- `Courses(course_id, course_name, credits, slot, instructor_id → Users, capacity)`
- `Registrations(registration_id, student_id → Users, course_id → Courses, status, UNIQUE(student_id, course_id))`

`data.sql` seeds a handful of instructors/students and physics/CS courses (some with intentional slot clashes, for testing the clash-detection logic).

> Passwords are stored and compared as plain text (see `app.js`'s `/login` route) — that's fine for a lab exercise but not how you'd do auth in production (use bcrypt-hashed passwords, as in [`lab6-ecommerce-app`](../lab6-ecommerce-app)).

## Running it

```bash
npm install
createdb course_portal
psql -d course_portal -f DDL.sql
psql -d course_portal -f data.sql
cp .env.example .env   # fill in your DB credentials
node app.js
```

Then visit `http://localhost:3000/login`.
