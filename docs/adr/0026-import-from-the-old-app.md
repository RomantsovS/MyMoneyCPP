# ADR-0026: Import from the old app (M8)

- **Status:** Accepted · 2026-12-21
- **Plan items:** D15, M8
- **Builds on:** ADR-0006 (operations and movements; level-3 categories merged), ADR-0010
  (the import is a CLI command), ADR-0013 (storage), ADR-0014 (unique names), ADR-0015
  (category groups), ADR-0020 (rates), ADR-0022 (refunds), ADR-0023 (debts and joint
  expenses; amended for this import), ADR-0024 (labels)

## Context

The old app (1C:Enterprise, used since 2012) has to hand its full history to MyMoney. Its own
backup file, written every 12 hours, turned out to be a complete export: an XDTO
serialization of a `ValueTable` with one object per row. The backup holds:

| 1C object | Notes |
|---|---|
| `Валюты` | ISO numeric codes; a cryptocurrency (USDT) has none |
| `Кошельки` | some with every operation type switched off |
| `Статьи` | 3 levels; folders and items; expense / income flags |
| `ФизЛица` | |
| `Метки` | no archive flag |
| `ВводОстатков` | opening balances |
| `Операция` | all posted, none marked for deletion |

There are no registers and no exchange rates in the file. The meaning of a document is
therefore taken from the old app's posting code, which the user supplied (the object and
manager modules of `Операция`, `ВводОстатков`, `ПроведениеСерверУТ`, and the register
structures). It writes four registers that matter:

| Register | Dimensions | Holds | In MyMoney |
|---|---|---|---|
| `Кошельки` (balance) | wallet, currency | money in wallets | account balances |
| `Долги` (balance) | person, currency, label | + when the person owes you | debt accounts (no label) |
| `Затраты` (turnovers) | category, wallet, type, currency, label | income +, expense − (your share) | the report |
| `ЗатратыОбщие` (turnovers) | the same | the whole joint amount | not needed |

The currency-lot registers (`КошелькиПартии`, `ПокупкиВалюты`, `ПродажиВалюты`) track the
rate at which foreign currency was bought; they change no balance and are not imported.

A document stores every field of every type: a field the form hid after the type was changed
keeps its value (a category on a transfer, a receiver wallet on an expense). Only the fields
that posting reads count.

Decided with the user on 2026-12-17 and 2026-12-21: read the backup file itself; import into
an empty database; no historical rates; a debt account may pay an expense or receive an
income (ADR-0023 amendment); debt changes that 1C kept out of its report get categories of
their own (option A; a separate "balance adjustment" type was rejected for now); expenses
without a wallet are paid from the same day's write-off; skipped and changed
documents are listed in a report.

## Decision

1. **Input: the old app's backup XML.** `mymoney-cli import <backup.xml>`. A small
   hand-written XML reader (pure C++, like the rate feeds' parser of ADR-0020) reads the
   subset the file uses: elements, attributes, text, the five predefined entities and
   numeric character references, a UTF-8 BOM. The catalogues and documents above are read
   by their `xsi:type`; constants and `ШаблоныЧтенияСМС` (SMS templates) are ignored. No new
   dependency.

2. **Into an empty database, all or nothing.** The command refuses a database that already
   has accounts, categories, people, labels or operations. The whole import runs in **one
   SQLite transaction**: the repositories' own transactions become savepoints inside it
   (the storage `Transaction` nests when a transaction is open). A failure leaves the
   database as it was. To import again (a newer backup, a fixed rule), the user starts from
   a new database file. Exchange rates and settings are not touched.

3. **Code: a new library `src/importer`** (`mymoney_importer`, pure C++23, depends on
   `core` only): the XML reader, the 1C model (plain structs of the rows), the mapping to
   drafts, the register replay (item 9) and an `ImportService` that writes through the
   existing `core` services, so every business rule still applies. The CLI command wires it
   to the storage. Tests use small synthetic XML fixtures, never the real backup.

4. **Catalogues.**
   - **Currencies:** by ISO numeric code (643 RUB, 840 USD, 978 EUR, 398 KZT); a currency
     without a code by its name (USDT). Missing currencies are added. An unknown currency,
     or an amount with more decimals than its currency, stops the import.
   - **Accounts:** a wallet becomes an account with the wallet's name and currency. A
     wallet with all four operation flags off is **archived**. `МинимальныйОстаток` is not
     imported (MyMoney warns below zero, ADR-0021); "may go below zero" is left off.
   - **Categories** (ADR-0006, ADR-0015):
     - a level-1 folder becomes a **group**; a level-2 item a **category** in it; a level-2
       folder a category too, with its level-3 items **merged** into it;
     - a group or a merged category whose items are of both kinds is **split** into
       "*X*" (expense) and "*X* (income)";
     - operations booked directly on a level-1 folder go to a category "*X* (other)" in
       that group;
     - a category's kind comes from its items' flags; an item without a kind that no
       document uses is skipped;
     - a name that is already taken (ADR-0014) gets its group's name in parentheses;
     - three categories at the top level are created for item 6: *Opening balance*
       (income), *Debt written off* (expense), *Debt credited* (income). All names can be
       renamed later.
   - **People** and **labels:** by name; all active (1C has no archive flag for them).
     Debt accounts are created on demand per person and currency (ADR-0023).

5. **Documents** are imported in date order, an original before its refunds. Only the date
   is kept (1C stores a local date and time). The comment and the label (`Метка`) are kept;
   amounts are `Сумма` unless stated. Each rule below reproduces 1C's register entries
   exactly:

   | 1C document | MyMoney |
   |---|---|
   | `ВводОстатков` | income *Opening balance* on the wallet |
   | Расход | expense from the wallet |
   | Доход | income on the wallet |
   | Доход on an expense category | an unlinked refund in that category (the same signed sum in that category) |
   | Перевод | transfer: `Сумма` out, `СуммаПриемник` in |
   | Долги · Дебет | transfer wallet → the person's debt account |
   | Долги · Кредит | transfer the person's debt account → wallet |
   | Долги · Списание, with a category | expense from the debt account, in that category |
   | Долги · Списание, without one | expense *Debt written off* from the debt account |
   | Долги · Зачисление, with a category | income on the debt account, in that category |
   | Долги · Зачисление, without one | income *Debt credited* on the debt account |
   | Долги with a negative amount | the opposite kind with the positive amount (Списание ↔ Зачисление, Дебет ↔ Кредит) |
   | joint Расход: paid by you, the person owes `СуммаДолг` | expense with that share on the person's debt account (ADR-0023) |
   | joint Расход: paid by the person (`Сумма` 0), you owe `СуммаДолг` | expense of `СуммаДолг` **from the person's debt account** (ADR-0023 amendment) |
   | joint Расход without a debt (no person or `СуммаДолг` 0) | plain expense |
   | Сторно of an expense | refund linked to it (ADR-0022), on the Сторно's own wallet; unlinked if that expense has shares |
   | Сторно of a joint expense | unlinked refund of `Сумма − СуммаДолг`, and for `СуммаДолг` a transfer from the person's debt account to the wallet |
   | Сторно of an income | the original income is **reduced** by the amount; its comment records the Сторно and its date |

   - **Expenses without a wallet** (e.g. 8 000 and 1 500 RUB on one day) are paid from
     the debt account of the **same day's write-off without a category** whose amount they
     add up to (9 500 RUB): they become expenses from that debt account in their own
     categories, and the write-off itself is used up. If they do not add up to such a
     write-off, the import stops.
   - Fields that posting does not read are ignored (a category on a transfer or a debt
     transfer, a receiver wallet on an expense, `ЗатратыОбщие`, `Курс`, `КурсПрямой`).

6. **Skipped documents** (they change no balance and no report):
   - Долги · Взаимозачет: moves a debt between two labels of one person;
   - a joint Расход with every amount zero;
   - a transfer from a wallet to itself with equal amounts;
   - a document marked for deletion or not posted (none today).

   A document that fits no rule, or whose 1C entries cannot be written as balanced
   MyMoney operations (e.g. a joint expense paid partly by you where you still owe the
   person: none today), **stops the import** with its date, type and amount.

7. **Import report.** Every document that is not imported one-to-one is listed: skipped,
   changed in kind (refund instead of income, an income reduced by its Сторно), split into
   two operations, paid from a debt account, moved to an "(other)" or split category, a
   renamed category. Each line has the 1C date, type, amount, currency, wallet or person,
   comment, and what happened. The report is written to a text file (`--report FILE`;
   default: next to the database, `<database>.import.txt`); the command prints a summary
   (counts per rule). The report holds private data; `.gitignore` covers it and the backup
   files.

8. **Progress.** `ImportService` reports progress through a callback (documents done,
   total). The CLI prints *"Imported 5 000 of 12 000 documents (41%)"* on stderr while it
   runs. An app page can use the same callback later.

9. **Check: the registers are replayed.** Independently of the mapping, the importer
   computes from the documents what 1C's registers held, literally following the posting
   queries: `Кошельки` per wallet, `Долги` per person and currency (labels summed),
   `Затраты` per category (mapped through item 4) and currency, each **per month**. After
   the operations are written it compares them with MyMoney: every account's balance at
   every month end, and the report's sums per category, currency and month. The expected
   differences are known and excluded: the three categories of item 6 (1C kept those
   amounts out of `Затраты`) and the months of a reduced income. Any other difference
   stops the import and names the account or category and the month. After a successful
   import the user compares today's balances with the old app once.

10. **Not imported:** exchange rates (none in the file; stored operations keep their own
    amounts, and balance history is "Later"); constants (display currency, main wallet,
    backup settings); SMS templates; the currency lots.

11. **Tests:** the XML reader (entities, BOM, nesting, errors); reading each 1C object from
    fixtures; every row of the table in item 5, the skips and the errors of item 6, the
    category rules of item 4, the expenses-without-a-wallet rule; the replay against
    hand-computed registers, and a mismatch that stops the import; rollback on failure;
    the CLI command (refuses a non-empty database, prints progress and the summary, writes
    the report); nested transactions in the storage contract tests.

## Alternatives considered

- **A custom exporter in 1C writing JSON** (proposed first). The mapping could be done in
  BSL, or 1C could dump raw objects. Rejected once the backup was seen: the backup already
  has everything, needs no 1C code, and every newer backup can be imported again.
- **Merging into an existing database** (a 1C-reference → MyMoney-id table, upserts).
  Needed only if MyMoney and the old app were used side by side and re-imported; the old app
  stays the main one until M9. Rejected: an extra table and update rules for a one-time job.
- **A balance-adjustment operation type** (one account, a signed amount, no category, never
  in the report) for opening balances and write-offs without a category. The report would
  match 1C exactly, and 1C's "don't count it" would be kept. Rejected for now (2026-12-21):
  a new type in `core`, the schema and the journal; the categories make those amounts
  visible and can be renamed. With categories the report differs from 1C only there:
  write-offs and credits without a category, and the opening balances.
- **Importing the joint Сторно as one operation** (a refund with shares). Needs a new shape
  for a rare case. Rejected: a refund and a transfer give the same balances.
- **Historical rates from the ECB/CBR archives.** No balance or report needs them yet.
  Left for balance history.
- **Checking against balances exported from 1C.** Needs a query run in 1C for every backup.
  The replay of item 9 needs nothing; the one manual check of today's balances covers a
  misreading of the posting code.

## Consequences

- The importer knows 1C's posting rules in one place, with a test for each; a backup with a
  case that no rule covers fails loudly instead of importing something wrong.
- The import needs nested transactions in `storage`; repositories behave as before outside
  a transaction.
- Debt accounts can now pay expenses and receive income (ADR-0023 amendment); the
  operation form in the app does not offer it yet.
- The report shows *Debt written off*, *Debt credited* and *Opening balance*, which the old
  app's report did not have.
- Getting the imported database onto the phone needs the backup/restore of M9 (until then:
  `adb`, as on the emulators).

## Amendment · 2026-12-21 — replacing a database that has data

Found on the first runs of the command (M8, step 6): a database that is not empty was only
refused, so the user had to find another file, and the message contradicted itself
(*"the old app's backup is imported into a new database file"*, then *"Nothing was
imported."*). Item 2 changes as follows; the rest of the decision stays.

Decided with the user:

1. **A database with data is replaced after a yes.** An empty database is imported into
   without a question, as before. Otherwise the command lists what the database holds and
   asks on the terminal:

   ```
   C:\Users\me\AppData\Local\MyMoney\mymoney.sqlite already has data:
   12 accounts, 940 operations, 35 categories, 3 people, 2 labels, 4 currencies, 120 exchange rates.
   Delete all of it and import the backup? [y/N]
   ```

   Only `y` or `yes` (in any case) goes on; anything else, an empty line included, ends with
   *"Nothing was imported."* `--replace` answers yes in advance, for scripts and tests. With
   no terminal on stdin and no `--replace`, the command does not wait for an answer; it
   stops with what the database holds and what to do:
   *"error: the database already has data (12 accounts, …): add --replace to delete it, or
   import into a new file with --db FILE"*.
   "Data" is any row the user could see: operations, accounts (debt accounts included),
   categories and groups, people, labels, currencies, exchange rates, settings.

2. **Everything is deleted**, so the result is the same as importing into a new file:
   operations, accounts, categories, people, labels, currencies, exchange rates and settings.
   The schema and its migrations stay. Deleting and importing run in **the same
   transaction** (item 2): if the import fails, the old data is still there, unchanged.
   Downloaded rates can be fetched again.

3. **A copy is kept first (desktop).** Before deleting, the command writes a consistent copy
   of the database (SQLite `VACUUM INTO`, which must run outside the transaction) next to it,
   `<database>.before-import-YYYY-MM-DD-HHMMSS.sqlite`, and names it in its output; the user
   deletes it once the import looks right. The time in the name means a second import never
   overwrites the copy of the data before the first one. If the copy cannot be written,
   nothing is deleted. If the import then fails, the copy is removed again: the database is
   unchanged. No copy is made of an empty database or of `:memory:`. The copy holds private
   data like the backup; `.gitignore` covers `*.before-import-*.sqlite`.

4. **Messages say what happened and what to do.** *"is imported into a new database file"*
   goes; a refusal names what the database holds and the two ways on (above). Every failure
   still ends with *"Nothing was imported."*, which is now true of the copy too.

5. **No hidden copies on Android.** The copy is a desktop rule: the CLI is desktop-only
   (ADR-0010) and the app has no import. If the app gets an import page, it must not leave
   copies in the app's private folder, where the user can neither see nor restore them; it
   offers the backup of M9 (*"Back up first?"*) before replacing instead.

**Code.** `core` and the importer do not change: `ImportOneCBackup` still requires an empty
database, and the command empties it inside the same transaction first. `storage` gets the
count of what a database holds, deleting all of it, and the copy (`VACUUM INTO`). The CLI
context gets `confirm` - a yes/no question that `main` asks on stdin when it is a terminal
and answers "no" otherwise - like `progress`. **Tests:** the question answered yes and no,
`--replace`, no terminal without `--replace`, an empty database not asked about, the copy
written and named, a failure that keeps the old data and removes the copy.

## Amendment · 2026-12-25 — debts are netted across labels

Found when the user compared the balances after importing a fresh backup. Every account
matched, but the old app can hold several separate debts with one person, each under its own
label, where MyMoney shows one net debt.

The cause is in the decision itself: `Долги` has a label dimension, a debt account has none
(ADR-0023), and the check of item 9 sums the labels on both sides, so it cannot see the
difference. The person's total is right. The operations keep their labels, but filtering by
a label does not give the old app's debt for it: the skipped Взаимозачет documents, which
move a debt between labels, are not in MyMoney.

Decided with the user: **it stays so.** One balance per person and currency, and an
operation may still have several labels (ADR-0024).

Alternatives considered:

- **A second person for the separate debt** (*"Anna (loan)"*), chosen with an import option.
  No change to the model, and Взаимозачет becomes a transfer between the two. Not needed
  now. It can still be done by hand, with a transfer for the balance; the old operations
  would stay under the first person.
- **Several named debts per person.** A migration and changes to the People tab, the account
  pickers and the CLI, for one case.
- **Debts split by label, as in 1C.** An operation can have several labels, so an amount
  would not belong to exactly one debt, and every trip label would become a debt of its own.
