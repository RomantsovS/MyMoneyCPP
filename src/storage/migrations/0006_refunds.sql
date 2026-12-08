-- Refunds (ADR-0022): a fourth operation type, and the link from a refund to
-- the expense it belongs to.
--
-- The type CHECK cannot be changed in place, so the table is rebuilt
-- (SQLite's "12 steps"; the migration runs with foreign keys off and checks
-- them before it commits). movement.operation_id refers to the table by name
-- and finds the new one. Dropping the old table drops its index too.
CREATE TABLE operation_new (
  id        INTEGER PRIMARY KEY,
  date      TEXT    NOT NULL
            CHECK (date GLOB '[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]'),
  type      TEXT    NOT NULL
            CHECK (type IN ('expense', 'income', 'transfer', 'refund')),
  comment   TEXT    NOT NULL DEFAULT '',
  -- The expense a refund belongs to; no cascade: an expense with refunds
  -- cannot be deleted.
  refund_of INTEGER REFERENCES operation (id)
            CHECK (refund_of IS NULL OR type = 'refund')
) STRICT;

INSERT INTO operation_new (id, date, type, comment)
SELECT id, date, type, comment FROM operation;

DROP TABLE operation;
ALTER TABLE operation_new RENAME TO operation;

CREATE INDEX operation_by_date ON operation (date);
CREATE INDEX operation_by_refund_of ON operation (refund_of);
