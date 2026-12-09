-- People and their debt accounts (ADR-0023).

CREATE TABLE person (
  id       INTEGER PRIMARY KEY,
  name     TEXT    NOT NULL CHECK (trim(name) <> ''),
  archived INTEGER NOT NULL DEFAULT 0 CHECK (archived IN (0, 1))
) STRICT;

CREATE UNIQUE INDEX person_name_unique ON person (name);

-- A debt account belongs to a person and has no name; your own account has a
-- name and no person. SQLite cannot add these checks to a table, so the
-- account table is rebuilt (foreign keys are off while migrations run).
CREATE TABLE account_new (
  id             INTEGER PRIMARY KEY,
  name           TEXT    CHECK (name IS NULL OR trim(name) <> ''),
  currency       TEXT    NOT NULL REFERENCES currency (code),
  archived       INTEGER NOT NULL DEFAULT 0 CHECK (archived IN (0, 1)),
  allow_negative INTEGER NOT NULL DEFAULT 0 CHECK (allow_negative IN (0, 1)),
  person_id      INTEGER REFERENCES person (id),
  CHECK ((person_id IS NULL) = (name IS NOT NULL)),
  -- A debt is negative whenever you owe the person.
  CHECK (person_id IS NULL OR allow_negative = 1)
) STRICT;

INSERT INTO account_new (id, name, currency, archived, allow_negative)
SELECT id, name, currency, archived, allow_negative FROM account;

DROP TABLE account;
ALTER TABLE account_new RENAME TO account;

-- NULL names (debt accounts) never clash: SQLite treats NULLs as distinct.
CREATE UNIQUE INDEX account_name_unique ON account (name);
-- One debt account per person and currency.
CREATE UNIQUE INDEX account_of_person ON account (person_id, currency)
WHERE person_id IS NOT NULL;

-- A person's debt accounts are archived and restored with the person.
CREATE TRIGGER person_archived AFTER UPDATE OF archived ON person
BEGIN
  UPDATE account SET archived = NEW.archived WHERE person_id = NEW.id;
END;
