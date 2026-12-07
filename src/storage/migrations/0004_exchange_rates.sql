-- Exchange rates and settings (ADR-0020).

-- Currency codes of 3 to 5 letters (USDT) and a rate source per currency.
-- A CHECK constraint cannot be changed in place, so the table is rebuilt
-- (SQLite's "12 steps"; the migration runs with foreign keys off and checks
-- them before it commits). account.currency refers to the table by name and
-- finds the new one.
CREATE TABLE currency_new (
  code         TEXT    PRIMARY KEY
               CHECK (length(code) BETWEEN 3 AND 5 AND code NOT GLOB '*[^A-Z]*'),
  minor_digits INTEGER NOT NULL CHECK (minor_digits BETWEEN 0 AND 4),
  rate_source  TEXT    NOT NULL DEFAULT 'auto'
               CHECK (rate_source IN ('auto', 'ecb', 'cbr', 'manual', 'off'))
) STRICT;

INSERT INTO currency_new (code, minor_digits)
SELECT code, minor_digits FROM currency;

DROP TABLE currency;
ALTER TABLE currency_new RENAME TO currency;

-- One rate per currency and day, as published: "units currency = value
-- quote" (base 'currency') or "units quote = value currency" (base 'quote');
-- value has 8 decimals (x 10^8).
CREATE TABLE exchange_rate (
  currency TEXT    NOT NULL REFERENCES currency (code),
  date     TEXT    NOT NULL
           CHECK (date GLOB '[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]'),
  quote    TEXT    NOT NULL REFERENCES currency (code)
           CHECK (quote <> currency),
  base     TEXT    NOT NULL CHECK (base IN ('currency', 'quote')),
  units    INTEGER NOT NULL CHECK (units > 0),
  value    INTEGER NOT NULL CHECK (value > 0),
  origin   TEXT    NOT NULL CHECK (origin IN ('ecb', 'cbr', 'manual')),
  PRIMARY KEY (currency, date)
) STRICT, WITHOUT ROWID;

CREATE INDEX exchange_rate_by_quote ON exchange_rate (quote);

-- Application settings: key -> text value (ADR-0020).
CREATE TABLE setting (
  key   TEXT PRIMARY KEY CHECK (key <> ''),
  value TEXT NOT NULL
) STRICT, WITHOUT ROWID;
