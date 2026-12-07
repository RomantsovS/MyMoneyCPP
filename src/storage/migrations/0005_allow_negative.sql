-- Accounts that may go below zero without a warning: credit cards, loans, and
-- the debt accounts of M7d (ADR-0021). Existing accounts warn.
ALTER TABLE account
  ADD COLUMN allow_negative INTEGER NOT NULL DEFAULT 0
  CHECK (allow_negative IN (0, 1));
