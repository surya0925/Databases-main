CREATE TABLE events(
    id SERIAL PRIMARY KEY,
    event_date DATE NOT NULL,
    start_time TIME NOT NULL,
    end_time TIME NOT NULL,
    title TEXT NOT NULL
);

CREATE TABLE invitations(
    event_id INTEGER NOT NULL,
    email TEXT NOT NULL,
    PRIMARY KEY (event_id,email),
    FOREIGN KEY (event_id) 
        REFERENCES events(id)
        ON DELETE CASCADE
);
