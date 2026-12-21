# ADR-0023: People, debts and joint expenses (M7d)

- **Status:** Accepted · 2026-12-09
- **Plan items:** D31, M7d
- **Builds on:** ADR-0006 (operations and movements; amended here), ADR-0012 (domain model),
  ADR-0014 (CLI), ADR-0017 (operation form), ADR-0019 (journal), ADR-0020 (totals in a
  chosen currency), ADR-0021 (accounts that may go below zero), ADR-0022 (refunds)

## Context

Money is lent to and borrowed from friends, and bills are shared: one person pays for
dinner, and the others owe their part. The old app records both, and its history (M8) must
keep the same balances and debts.

The direction was decided on 2026-10-27: a person's debt is an **account per person and
currency**; lending, borrowing and repaying are **transfers**; a joint expense is **one
operation** in which the payer's account pays the total and each person's share goes to
their debt account, all with the expense's category.

The old app stores a joint expense in two registers: the balances register gets −90 on the
card (and the debts), the expenses register gets 30, your share. Here one `movement` table
plays both roles (ADR-0006): a movement changes an account's balance, and with a category it
is also an expense entry. The expense of an operation is the sum of its movements with a
category.

Decided with the user on 2026-12-09: keep the one movement table; the Accounts page shows
only your own money; a refund cannot be linked to a joint expense yet. When a friend pays
for you, nothing is recorded until you pay them back - that is a plain expense from your
account, as in the old app.

## Decision

1. **People catalogue.** A `person` table: id, name (unique, not empty), archived. In
   `core`: `Person`, `PersonId`, `PersonRepository` (`Add`, `Get`, `GetByName`, `List`,
   `Rename`, `SetArchived`) and the name rules in a `PersonService`, like accounts.

2. **Debt accounts.** A debt account is an account with a `person_id`, one per person and
   currency. It has no name of its own: it is shown as *"Anna · EUR"*. It always may go below
   zero (ADR-0021), so it never causes a balance warning. Its balance is **positive when the
   person owes you** and negative when you owe them; the UI says *"owes you 30.00 EUR"* or
   *"you owe 12.00 USD"*.
   - Created **on demand**: `DebtService::DebtAccount(person, currency)` returns the
     person's account in that currency and creates it if there is none.
   - `AccountRepository::List()` keeps returning **your own accounts only**, so the Accounts
     page, its total and the account pickers stay as they are. `ListDebtAccounts()` returns
     the debt accounts. `Get(id)` returns either kind.
   - An archived person's debt accounts are archived with them (one transaction), so they
     get no new operations and their history is frozen (ADR-0019). A person can be archived
     only when all their debts are zero.

3. **Lending, borrowing, repaying** are transfers with a debt account on one side: lending
   100 is `Card → Anna · EUR`, Anna paying back is `Anna · EUR → Card`. A repayment in
   another currency is a cross-currency transfer (`Anna · USD → Card`, ADR-0021). No new
   shapes.

4. **Joint expense: the expense shape is extended** (amends ADR-0006, no new type):

   | Type | Movements |
   |---|---|
   | expense | 1 + n: the **payer** - negative, the total, on one of your own accounts; then n ≥ 0 **shares** - positive, each on a different debt account in the payer's currency. All with the same expense category. |

   - The shares add up to **at most the total**; your share is the rest, and may be zero
     (paying entirely for others).
   - `OperationDraft::Expense(date, account, category, amount, comment, shares)`, where a
     share is a debt account and a positive amount; a plain expense has no shares.
   - Example, dinner for 90.00 shared with Anna and Boris:
     `Card −90.00 Food`, `Anna · EUR +30.00 Food`, `Boris · EUR +30.00 Food`. Card goes
     down by 90, Anna and Boris owe 30 each, and *Food* sums to −30, your share.
   - Income, refunds and the payer of an expense are always your own accounts. Debt
     accounts appear only in transfers and as shares.

5. **Refunds** (ADR-0022): a refund **cannot be linked** to an expense with shares
   (`kRuleViolation`). An unlinked refund of your share is possible, and the debts are
   corrected with transfers. A split refund that mirrors the shares can come later if the
   old app's history needs it (M8).

6. **People tab** (a third tab next to Accounts and Journal):
   - each person with their non-zero balances per currency, and two totals in the display
     currency (ADR-0020): *Owed to you* and *You owe*;
   - add, rename and archive a person; a *Show archived* switch, as on the Accounts page;
   - tapping a person opens the journal filtered to their debt accounts.

7. **Operation form:**
   - **Transfer:** the account pickers get a *People* section. A person with debts shows one
     row per currency (*"Anna · USD"*), and every active person shows a row *"Anna"*: a debt
     in the other account's currency, created when the transfer is saved.
   - **Expense:** *Split with…* adds rows of a person and an amount; *Split equally* divides
     the total between you and them (the others get the amount rounded down to the minor
     unit, the remainder is yours); a line shows *"Your share: 30.00"*. Saving refuses
     shares larger than the total.
   - The *Refund* button is not shown for an expense with shares.

8. **Journal (app and CLI):** a joint expense shows the payer's account and the total, and a
   note *"your share 30.00 · Anna 30.00, Boris 30.00"*. The account filter can select a
   person (all their debt accounts). The category filter shows the joint expense, because
   all its movements have the category.

9. **CLI:**
   - `person add NAME`, `person rename NAME NEW`, `person archive NAME`, and `people`: the
     balances per person and currency with the two totals.
   - In `transfer`, a person is written `@Anna` (a debt in the other account's currency) or
     `@Anna:USD`.
   - `expense <account> <category> <amount> --share Anna=30 --share Boris=30`, or
     `--split Anna,Boris` for equal shares.

10. **Storage:** migration `0007_people.sql`. The `person` table; the `account` table is
    rebuilt (as `operation` was in 0006) with `person_id INTEGER REFERENCES person (id)`, a
    name that is required only without a person
    (`CHECK ((person_id IS NULL) = (name IS NOT NULL))`), `allow_negative = 1` required for
    debt accounts, the unique name index limited to own accounts, and a unique index on
    `(person_id, currency)`. The fakes mirror these constraints; the contract tests cover
    both.

11. **Report (M7f):** sums of movements by category already count only your share. Nothing
    to build now.

12. **Tests:** the expense shape with shares (sum, currency, own payer, distinct debt
    accounts) and the refund rule in `core`; the debt account on demand, archiving and the
    migration on a database with data in the contract tests; *Split equally* and the
    rounding, the People section of the pickers in `mymoney_ui_tests`; `person`, `people`,
    `@Anna` and `--share`/`--split` in the CLI tests.

## Alternatives considered

- **Two registers, as in the old app** (a separate table of category amounts written next to
  the movements). Familiar, and the expense amount could be anything, but every expense
  would store its amount twice and `core` would have to keep the two in agreement; all
  existing data, the journal, filters and refunds would change. Rejected: the movements
  already are the expense register.
- **A new operation type `joint`.** Every place that handles expenses (journal, category
  filter, refunds, the report) would need a second case. Rejected: a joint expense is an
  expense with shares.
- **An expense paid by a friend from their debt account** (in the plan until now). The user
  does not record these; paying the friend back is a plain expense. Dropped from M7d; the
  model allows it later.
- **Debts in the Accounts total (net worth).** Rejected: the total stays your own money.
- **Debt accounts as named accounts** (*"Anna EUR"* typed by the user). Renaming a person
  would mean renaming accounts, and the names would clash with your own accounts. Rejected.

## Consequences

- An expense has one or more movements; code that took the expense's only movement now
  takes the payer's (the first, negative one).
- The `account` table is rebuilt once; an old database is migrated on open.
- People's balances are ordinary account balances, so the balance service, the rate
  conversion and the journal work for them unchanged.
- A refund of a joint expense takes a refund and transfers until split refunds exist.

## Amendment · 2026-12-21 — a debt account may pay an expense or receive an income

Found while designing the import (M8, ADR-0026): the old app records what decision 4 and the
alternative *"an expense paid by a friend"* left out. Some joint expenses
were paid entirely by the other person (your share is an expense, and you owe them); some
debt write-offs and credits carry a category, so 1C counts them as an expense or an income
although no wallet changes; and an expense can be paid by writing off what a person owes.
Without this, the import could not keep those balances and the report.

Decided with the user: **a debt account may be the account of an expense or of an income.**

- An expense from a debt account: the person paid for you (or you write off what they owed
  you as a cost). `Anna · EUR −30.00 Food`: your *Food* is 30.00, and Anna's balance goes
  down by 30 - you owe her 30 more, or she owes you 30 less. Such an expense has **no shares**.
- An income on a debt account: `Anna · EUR +50.00 Gifts` - she owes you 50 more.
- Refunds still go to your own accounts, and the payer of an expense with shares is still
  one of your own accounts.
- `OperationService` relaxes the account rule of decision 4 for these two cases; the
  journal and the People tab show them like any operation of the debt account; a debt
  account never causes a balance warning (decision 2).
- The core and the CLI allow it now (the import needs it). The operation form in the app
  does not offer a person's account as the payer yet; that can come later.
