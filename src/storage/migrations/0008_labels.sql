-- Labels on operations (ADR-0024).

CREATE TABLE label (
  id       INTEGER PRIMARY KEY,
  name     TEXT    NOT NULL CHECK (trim(name) <> ''),
  archived INTEGER NOT NULL DEFAULT 0 CHECK (archived IN (0, 1))
) STRICT;

CREATE UNIQUE INDEX label_name_unique ON label (name);

-- Which operation has which label. Deleting an operation removes its links;
-- a label that an operation has cannot be deleted.
CREATE TABLE operation_label (
  operation_id INTEGER NOT NULL REFERENCES operation (id) ON DELETE CASCADE,
  label_id     INTEGER NOT NULL REFERENCES label (id) ON DELETE RESTRICT,
  PRIMARY KEY (operation_id, label_id)
) STRICT, WITHOUT ROWID;

-- The primary key finds an operation's labels; this finds a label's
-- operations (the journal filter, the count on the Labels page).
CREATE INDEX operation_label_by_label ON operation_label (label_id);
