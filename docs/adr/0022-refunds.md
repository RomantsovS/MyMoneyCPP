# ADR-0022: Refunds (M7c)

- **Status:** Accepted · 2026-12-08
- **Plan items:** D30, M7c
- **Builds on:** ADR-0006 (operations and movements; amended here), ADR-0012 (domain model),
  ADR-0014 (CLI), ADR-0017 (operation form), ADR-0019 (journal, editing), ADR-0021 (balance
  check)

## Context

Money comes back for an expense: a returned ticket, a cancelled order, a partial refund in a
shop. Entered as income it would inflate income and leave the expense too high in the
report. The old app has refunds, and its history (M8) must keep them.

The direction was decided on 2026-10-27: a refund is its own operation type, reduces the
expense's category, is linked to the original expense, and counts on its own date (cash
basis), so balances are correct on every day.

## Decision

1. **A new operation type `refund`** (`OperationType::kRefund`, `'refund'` in the database).
   Its shape amends ADR-0006:

   | Type | Movements |
   |---|---|
   | refund | 1: **positive**, on an account, with an **expense** category |

   Balances stay sums of movements; nothing else in the ledger changes.

2. **The link is optional.** An operation has `refund_of`, the id of the original expense,
   or nothing. A refund without a link is still valid: cashback, or money back for an
   expense that is not in the app (e.g. older than the import). Only a refund can have a
   link, and only to an **expense** (not income, a transfer or another refund).
   `OperationDraft::Refund(date, account, category, amount, comment, refund_of)`;
   `OperationDraft::refund_of()` is `nullopt` for every other type.

3. **Rules for a linked refund** (`OperationService`, on Post and Update; `kRuleViolation`):
   - the original exists and is an expense;
   - the refund's account (any active account) has the **original's currency**: a refund
     to another currency is a refund plus a transfer;
   - the refund's category **is the original's category**; the frontends fill it in;
   - the refund is dated **on or after** the original.

   An expense may have several refunds (partial refunds); they add up.

4. **Rules for an expense that has refunds:**
   - It **cannot be deleted** (`kRuleViolation`: "This expense has refunds; delete them
     first"). The database refuses it too (`refund_of` is a foreign key without a cascade).
   - When it is edited, it stays an expense, its account keeps the refunds' currency, and
     its date stays on or before its earliest refund.
   - **Its refunds follow its category:** when the expense's category changes, the
     repository's `Replace` changes the category of its refunds in the same transaction.
     So the report can never keep a refund in a category the expense has left.

5. **Over-refund warning** (advice, not a rule, like ADR-0021's balance check): when the
   refunds of an expense would add up to more than the expense - a new or edited refund, or
   an expense edited to a smaller amount - saving warns: *"Refunds of 'Train ticket' would be
   120.00 EUR, more than the expense (100.00 EUR)."* In `core`, a check next to
   `BalanceService::CheckDraft` returns these warnings together with the below-zero ones.

6. **Storage:** migration `0006_refunds.sql`. SQLite cannot change a `CHECK`, so the
   `operation` table is rebuilt (new table, copy, drop, rename, with foreign keys off for the
   copy): the type check gets `'refund'`, a new column
   `refund_of INTEGER REFERENCES operation (id)`, a check
   `refund_of IS NULL OR type = 'refund'`, and an index on `refund_of`. Repository:
   `OperationFilter::refund_of` (the refunds of one expense) and one grouped query, the
   refunded total for a list of expenses (one query per journal page). The fakes mirror the
   foreign key and the category rule; the contract tests cover both.

7. **Journal (app and CLI):** an expense with refunds shows *"refunded 90.00 of 100.00"*,
   in the warning colour when the refunds are more. A refund row shows *Refund* and its
   category, with a `+` amount. A category filter shows the expense and its refunds together,
   because both have the category.

8. **Operation form:**
   - The editor of a stored expense gets a **Refund** button (not for archived accounts,
     ADR-0019). It opens a new refund linked to it: the account, the category and the amount
     not yet refunded are filled in, the date is today. The category is locked; a line shows
     *"Refund of 'Train ticket', 5 Nov 2026, 100.00 EUR"*. The account picker offers only
     accounts in the original's currency.
   - A fourth tab **Refund** enters a refund without a link (expense categories, any
     account).
   - Editing a linked refund shows the same line; the link is not changed in the form.
   - The "Save anyway?" dialog lists over-refund and below-zero warnings together.

9. **CLI:**
   - `refund <account> <category> <amount> [--date D] [--comment TEXT]` - without a link.
   - `refund --of <id> [<amount>] [--account NAME] [--date D] [--comment TEXT]` - linked;
     the default account is the original's, the default amount what is not refunded yet,
     the category is the original's.
   - Operation ids become visible: the journal gets an `#id` column, and the "Added ..."
     lines name the new id.
   - Over-refund warnings are printed after saving, like the below-zero warnings; the exit
     code stays 0.

10. **Report (M7f):** a refund counts on its own date in its category, as a negative
    expense. Nothing to build now.

11. **Tests:** the shape and link rules, the original's edit and delete rules, the
    over-refund check (several refunds, edits in either direction) in `core`; the migration
    on a database with data, the foreign key, the category following its expense and the
    refunded totals in the contract tests; the Refund button, the locked category and the
    pre-filled amount in `mymoney_ui_tests`; both `refund` forms, ids and warnings in the CLI
    tests.

## Alternatives considered

- **A refund as income in a special category.** Simple, but income would grow and the
  expense would not shrink; the report would be wrong. Rejected (the plan's direction).
- **A refund as a negative expense movement on the original operation.** Would move the
  money to the expense's date and change past balances. Rejected: cash basis.
- **A link required for every refund.** Cashback and refunds of expenses older than the
  data could not be entered. Rejected.
- **A refund's category independent of the original.** The report could keep a refund in a
  category the expense has left. Rejected.
- **Deleting an expense with its refunds, or unlinking them.** Deleting would change
  balances on the refunds' dates; unlinking would keep money whose reason is gone. The user
  decides by deleting the refunds first.
- **Refunds in another currency.** "Refunded X of Y" and the over-refund check would need a
  rate; a refund plus a transfer says the same exactly.

## Consequences

- Four operation types; every `switch` on `OperationType` gets a case.
- The `operation` table is rebuilt once; an old database is migrated on open.
- Deleting an expense with refunds takes two steps.
- The CLI shows operation ids, which M7d and M8 can use too.
