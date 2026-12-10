#include "storage/sqlite_operation_repository.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/strong_id.h"
#include "storage/query_helpers.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"
#include "storage/sqlite/transaction.h"
#include "storage/text_mapping.h"

namespace mymoney::storage {
namespace {

// The stored parts of an operation, before they are validated again.
struct StoredOperation {
  std::chrono::year_month_day date;
  core::OperationType type;
  std::string comment;
  std::optional<core::OperationId> refund_of;
  std::vector<core::Movement> movements;
};

std::unexpected<core::Error> Corrupt(core::OperationId id,
                                     std::string_view what) {
  return core::MakeError(
      core::ErrorCode::kStorage,
      std::format("operation {} in the database is invalid: {}", id.value(),
                  what));
}

// Reads a movement row (account_id, category_id, amount_minor, currency).
core::Result<core::Movement> ReadMovement(const sqlite::Statement& row) {
  const auto amount = row.Column<std::int64_t>(2);
  // Bounds first: the factories negate amounts, and negating INT64_MIN
  // would break a precondition of Money.
  if (amount < -core::Money::kMaxInputMinorUnits ||
      amount > core::Money::kMaxInputMinorUnits) {
    return core::MakeError(
        core::ErrorCode::kStorage,
        std::format("movement amount {} is out of range", amount));
  }
  return core::CurrencyCode::Parse(row.Column<std::string>(3))
      .transform([&](core::CurrencyCode currency) {
        const auto category_id = row.Column<std::optional<std::int64_t>>(1);
        return core::Movement{
            .account_id = core::AccountId(row.Column<std::int64_t>(0)),
            .category_id = category_id.transform(
                [](std::int64_t value) { return core::CategoryId(value); }),
            .amount = core::Money(amount, currency)};
      });
}

// Turns stored rows back into a draft through the M1 factories, so every
// shape rule of ADR-0006 is checked again.
core::Result<core::OperationDraft> Rebuild(core::OperationId id,
                                           StoredOperation stored) {
  const std::vector<core::Movement>& movements = stored.movements;
  if (stored.refund_of.has_value() &&
      stored.type != core::OperationType::kRefund) {
    return Corrupt(id, "only a refund can belong to an expense");
  }
  switch (stored.type) {
    case core::OperationType::kExpense: {
      // The payer first (inserted first, read by id), then the shares of a
      // joint expense (ADR-0023), all with the same category.
      if (movements.empty() || !movements.front().category_id ||
          std::ranges::any_of(movements, [&](const core::Movement& movement) {
            return movement.category_id != movements.front().category_id;
          })) {
        return Corrupt(id, "expected movements with one category");
      }
      const core::Movement& payer = movements.front();
      std::vector<core::Share> shares;
      for (const core::Movement& movement : movements | std::views::drop(1)) {
        shares.push_back(
            {.account_id = movement.account_id, .amount = movement.amount});
      }
      // Stored signed (negative); the factory takes the positive amount.
      return core::OperationDraft::Expense(
          stored.date, payer.account_id, *payer.category_id, -payer.amount,
          std::move(stored.comment), std::move(shares));
    }
    case core::OperationType::kIncome: {
      if (movements.size() != 1 || !movements.front().category_id) {
        return Corrupt(id, "expected one movement with a category");
      }
      const core::Movement& movement = movements.front();
      return core::OperationDraft::Income(
          stored.date, movement.account_id, *movement.category_id,
          movement.amount, std::move(stored.comment));
    }
    case core::OperationType::kTransfer: {
      if (movements.size() != 2) {
        return Corrupt(id, "a transfer needs two movements");
      }
      // Inserted in this order by Add(): first out, then in.
      const core::Movement& out = movements.front();
      const core::Movement& in = movements.back();
      return core::OperationDraft::Transfer(
          stored.date, out.account_id, -out.amount, in.account_id, in.amount,
          std::move(stored.comment));
    }
    case core::OperationType::kRefund: {
      if (movements.size() != 1 || !movements.front().category_id) {
        return Corrupt(id, "expected one movement with a category");
      }
      const core::Movement& movement = movements.front();
      return core::OperationDraft::Refund(
          stored.date, movement.account_id, *movement.category_id,
          movement.amount, std::move(stored.comment), stored.refund_of);
    }
  }
  return Corrupt(id, "unknown operation type");
}

// Inserts the movements of `draft` for operation `id`, in their order (first
// out, then in, for a transfer). The caller holds the transaction.
core::Status InsertMovements(sqlite::Database& db, core::OperationId id,
                             const core::OperationDraft& draft) {
  for (const core::Movement& movement : draft.movements()) {
    const std::optional<std::int64_t> category_id =
        movement.category_id.transform(
            [](core::CategoryId category) { return category.value(); });
    if (core::Status status = db.Run(
            "INSERT INTO movement (operation_id, account_id, category_id, "
            "amount_minor) VALUES (?1, ?2, ?3, ?4)",
            id.value(), movement.account_id.value(), category_id,
            movement.amount.minor_units());
        !status) {
      return status;
    }
  }
  return {};
}

// A LIKE pattern that matches `text` anywhere, with every character of it
// meaning itself: % and _ (and the escape character) are escaped.
std::string ContainsPattern(std::string_view text) {
  std::string pattern = "%";
  for (const char c : text) {
    if (c == '%' || c == '_' || c == '\\') {
      pattern += '\\';
    }
    pattern += c;
  }
  pattern += '%';
  return pattern;
}

// Which operations `o` match an OperationFilter (ADR-0019, ADR-0025):
// List() and SumByCategory() share it, so they always agree. Every part is
// optional: a NULL parameter makes its condition true. A category filter
// also matches the categories of a group (c.parent_id). Parameters ?1 to ?8,
// from FilterArguments().
constexpr std::string_view kFilterWhere =
    "(?1 IS NULL OR o.date >= ?1) "
    "AND (?2 IS NULL OR o.date <= ?2) "
    "AND (?3 IS NULL OR EXISTS (SELECT 1 FROM movement fm "
    "WHERE fm.operation_id = o.id AND fm.account_id = ?3)) "
    "AND (?4 IS NULL OR EXISTS (SELECT 1 FROM movement fm "
    "JOIN category c ON c.id = fm.category_id "
    "WHERE fm.operation_id = o.id "
    "AND (c.id = ?4 OR c.parent_id = ?4))) "
    "AND (?5 IS NULL OR o.comment LIKE ?5 ESCAPE '\\') "
    "AND (?6 IS NULL OR o.refund_of = ?6) "
    "AND (?7 IS NULL OR EXISTS (SELECT 1 FROM movement fm "
    "JOIN account a ON a.id = fm.account_id "
    "WHERE fm.operation_id = o.id AND a.person_id = ?7)) "
    "AND (?8 IS NULL OR EXISTS (SELECT 1 FROM operation_label "
    "l WHERE l.operation_id = o.id AND l.label_id = ?8))";

// The parameters ?1 to ?8 of kFilterWhere.
auto FilterArguments(const core::OperationFilter& filter) {
  return std::tuple(
      filter.from.transform(DateToText), filter.to.transform(DateToText),
      filter.account_id.transform(
          [](core::AccountId id) { return id.value(); }),
      filter.category_id.transform(
          [](core::CategoryId id) { return id.value(); }),
      filter.comment_contains.transform(
          [](const std::string& text) { return ContainsPattern(text); }),
      filter.refund_of.transform(
          [](core::OperationId id) { return id.value(); }),
      filter.person_id.transform([](core::PersonId id) { return id.value(); }),
      filter.label_id.transform([](core::LabelId id) { return id.value(); }));
}

// Loads operation `id` without its labels.
core::Result<core::Operation> LoadOperation(sqlite::Database& db,
                                            core::OperationId id) {
  core::Result<sqlite::Statement> select_operation = db.Prepare(
      "SELECT date, type, comment, refund_of FROM operation WHERE id = ?1",
      id.value());
  if (!select_operation) {
    return std::unexpected(std::move(select_operation).error());
  }
  const core::Result<bool> found = select_operation->Step();
  if (!found) {
    return std::unexpected(found.error());
  }
  if (!*found) {
    return core::MakeError(core::ErrorCode::kNotFound,
                           std::format("no operation with id {}", id.value()));
  }
  const core::Result<std::chrono::year_month_day> date =
      DateFromText(select_operation->Column<std::string>(0));
  const core::Result<core::OperationType> type =
      OperationTypeFromText(select_operation->Column<std::string>(1));
  if (!date || !type) {
    return Corrupt(id, !date ? date.error().message : type.error().message);
  }
  StoredOperation stored{
      .date = *date,
      .type = *type,
      .comment = select_operation->Column<std::string>(2),
      .refund_of =
          select_operation->Column<std::optional<std::int64_t>>(3).transform(
              [](std::int64_t value) { return core::OperationId(value); }),
      .movements = {},
  };

  // The currency is not stored with a movement: it is the account's currency.
  const core::Status movements_read =
      db.Prepare(
            "SELECT m.account_id, m.category_id, m.amount_minor, a.currency "
            "FROM movement m JOIN account a ON a.id = m.account_id "
            "WHERE m.operation_id = ?1 ORDER BY m.id",
            id.value())
          .and_then([&](sqlite::Statement select) {
            return select.ForEachRow([&](const sqlite::Statement& row) {
              return ReadMovement(row).transform([&](core::Movement movement) {
                stored.movements.push_back(movement);
              });
            });
          });
  if (!movements_read) {
    return std::unexpected(movements_read.error());
  }

  core::Result<core::OperationDraft> draft = Rebuild(id, std::move(stored));
  if (!draft) {
    // Errors from the factories are input errors; here they mean the stored
    // data is damaged.
    if (draft.error().code == core::ErrorCode::kStorage) {
      return std::unexpected(std::move(draft).error());
    }
    return Corrupt(id, draft.error().message);
  }
  return core::Operation{.id = id, .draft = std::move(*draft)};
}

// Inserts the links of `draft`'s labels for operation `id` (ADR-0024). The
// caller holds the transaction.
core::Status InsertLabels(sqlite::Database& db, core::OperationId id,
                          const core::OperationDraft& draft) {
  for (const core::LabelId label : draft.labels()) {
    if (core::Status status =
            db.Run("INSERT INTO operation_label (operation_id, label_id) "
                   "VALUES (?1, ?2)",
                   id.value(), label.value());
        !status) {
      return status;
    }
  }
  return {};
}

// Reads the labels of all `operations` in one query and sets them on their
// drafts (ADR-0024).
core::Status AttachLabels(sqlite::Database& db,
                          std::span<core::Operation> operations) {
  if (operations.empty()) {
    return {};
  }
  // The ids as a JSON array, read back by json_each: one parameter for any
  // number of operations.
  std::string ids;
  for (const core::Operation& operation : operations) {
    ids += std::format("{}{}", ids.empty() ? "[" : ",", operation.id.value());
  }
  ids += ']';
  std::map<core::OperationId, std::vector<core::LabelId>> labels;
  return db
      .Prepare(
          "SELECT operation_id, label_id FROM operation_label "
          "WHERE operation_id IN (SELECT value FROM json_each(?1)) "
          "ORDER BY operation_id, label_id",
          ids)
      .and_then([&](sqlite::Statement select) {
        return select.ForEachRow([&](const sqlite::Statement& row)
                                     -> core::Status {
          labels[core::OperationId(row.Column<std::int64_t>(0))].emplace_back(
              row.Column<std::int64_t>(1));
          return {};
        });
      })
      .transform([&] {
        for (core::Operation& operation : operations) {
          if (const auto it = labels.find(operation.id); it != labels.end()) {
            operation.draft.SetLabels(std::move(it->second));
          }
        }
      });
}

std::optional<std::int64_t> RefundOfValue(const core::OperationDraft& draft) {
  return draft.refund_of().transform(
      [](core::OperationId id) { return id.value(); });
}

}  // namespace

SqliteOperationRepository::SqliteOperationRepository(sqlite::Database* db)
    : db_(db) {
  core::Check(db_ != nullptr, "SqliteOperationRepository needs a Database");
}

core::Result<core::Operation> SqliteOperationRepository::Add(
    const core::OperationDraft& draft) {
  // A scope guard: any early return below rolls everything back.
  core::Result<sqlite::Transaction> transaction =
      sqlite::Transaction::Begin(*db_);
  if (!transaction) {
    return std::unexpected(std::move(transaction).error());
  }
  if (core::Status status =
          db_->Run("INSERT INTO operation (date, type, comment, refund_of) "
                   "VALUES (?1, ?2, ?3, ?4)",
                   DateToText(draft.date()), OperationTypeToText(draft.type()),
                   draft.comment(), RefundOfValue(draft));
      !status) {
    return std::unexpected(std::move(status).error());
  }
  const core::OperationId id(db_->LastInsertId());
  if (core::Status status = InsertMovements(*db_, id, draft).and_then([&] {
        return InsertLabels(*db_, id, draft);
      });
      !status) {
    return std::unexpected(std::move(status).error());
  }
  return transaction->Commit().transform(
      [&] { return core::Operation{.id = id, .draft = draft}; });
}

core::Result<core::Operation> SqliteOperationRepository::Replace(
    core::OperationId id, const core::OperationDraft& draft) {
  // One transaction (ADR-0019): if any step fails - e.g. a trigger refuses a
  // movement - the old operation stays exactly as it was.
  core::Result<sqlite::Transaction> transaction =
      sqlite::Transaction::Begin(*db_);
  if (!transaction) {
    return std::unexpected(std::move(transaction).error());
  }
  if (core::Status status =
          db_->Run("UPDATE operation SET date = ?2, type = ?3, comment = ?4, "
                   "refund_of = ?5 WHERE id = ?1",
                   id.value(), DateToText(draft.date()),
                   OperationTypeToText(draft.type()), draft.comment(),
                   RefundOfValue(draft));
      !status) {
    return std::unexpected(std::move(status).error());
  }
  if (db_->ChangedRows() == 0) {
    return core::MakeError(core::ErrorCode::kNotFound,
                           std::format("no operation with id {}", id.value()));
  }
  if (core::Status status =
          db_->Run("DELETE FROM movement WHERE operation_id = ?1", id.value())
              .and_then([&] { return InsertMovements(*db_, id, draft); })
              .and_then([&] {
                return db_->Run(
                    "DELETE FROM operation_label WHERE operation_id = ?1",
                    id.value());
              })
              .and_then([&] { return InsertLabels(*db_, id, draft); });
      !status) {
    return std::unexpected(std::move(status).error());
  }
  // The refunds of an expense follow its category (ADR-0022).
  if (draft.type() == core::OperationType::kExpense) {
    const std::optional<core::CategoryId> category =
        draft.movements().front().category_id;
    if (core::Status status = db_->Run(
            "UPDATE movement SET category_id = ?2 WHERE operation_id IN "
            "(SELECT id FROM operation WHERE refund_of = ?1)",
            id.value(),
            category.transform([](core::CategoryId c) { return c.value(); }));
        !status) {
      return std::unexpected(std::move(status).error());
    }
  }
  return transaction->Commit().transform(
      [&] { return core::Operation{.id = id, .draft = draft}; });
}

core::Status SqliteOperationRepository::Delete(core::OperationId id) {
  // Its movements and label links follow (ON DELETE CASCADE, migrations
  // 0001 and 0008).
  return db_->Run("DELETE FROM operation WHERE id = ?1", id.value())
      .and_then([&]() -> core::Status {
        if (db_->ChangedRows() == 0) {
          return core::MakeError(
              core::ErrorCode::kNotFound,
              std::format("no operation with id {}", id.value()));
        }
        return {};
      });
}

core::Result<core::Operation> SqliteOperationRepository::Get(
    core::OperationId id) {
  core::Result<core::Operation> operation = LoadOperation(*db_, id);
  if (!operation) {
    return operation;
  }
  return AttachLabels(*db_, std::span(&*operation, 1)).transform([&] {
    return std::move(*operation);
  });
}

core::Result<std::vector<core::Operation>> SqliteOperationRepository::List(
    const core::OperationFilter& filter) {
  // Step 1: the ids, in the requested order. LIMIT -1 means no limit.
  const std::string_view direction =
      filter.order == core::OperationOrder::kNewestFirst ? "DESC" : "ASC";
  const std::string sql = std::format(
      "SELECT o.id FROM operation o WHERE {0} "
      "ORDER BY o.date {1}, o.id {1} LIMIT ?9",
      kFilterWhere, direction);
  const core::Result<std::vector<core::OperationId>> ids = std::apply(
      [&](const auto&... arguments) {
        return internal::QueryAll<core::OperationId>(
            *db_, sql,
            [](const sqlite::Statement& row)
                -> core::Result<core::OperationId> {
              return core::OperationId(row.Column<std::int64_t>(0));
            },
            arguments..., filter.limit.value_or(-1));
      },
      FilterArguments(filter));
  if (!ids) {
    return std::unexpected(ids.error());
  }

  // Step 2: load each one, which validates it again. (One query per
  // operation - fast enough for a personal database; can become a single
  // JOIN if a journal ever gets slow.)
  std::vector<core::Operation> operations;
  operations.reserve(ids->size());
  for (const core::OperationId id : *ids) {
    core::Result<core::Operation> operation = LoadOperation(*db_, id);
    if (!operation) {
      return std::unexpected(std::move(operation).error());
    }
    operations.push_back(std::move(*operation));
  }
  // Step 3: the labels of all of them, in one query.
  return AttachLabels(*db_, operations).transform([&] {
    return std::move(operations);
  });
}

core::Result<core::Operation> SqliteOperationRepository::Latest(
    core::OperationType type) {
  return internal::QueryOne(
             *db_,
             "SELECT id FROM operation WHERE type = ?1 ORDER BY id DESC LIMIT "
             "1",
             std::format("no {} yet", OperationTypeToText(type)),
             [](const sqlite::Statement& row)
                 -> core::Result<core::OperationId> {
               return core::OperationId(row.Column<std::int64_t>(0));
             },
             OperationTypeToText(type))
      .and_then([&](core::OperationId id) { return Get(id); });
}

core::Result<std::vector<core::CategoryId>>
SqliteOperationRepository::RecentCategories(core::OperationType type,
                                            int limit) {
  core::Check(limit >= 0, "RecentCategories needs a limit >= 0");
  // Each category once, ordered by its newest operation of this type.
  return internal::QueryAll<core::CategoryId>(
      *db_,
      "SELECT m.category_id FROM movement m "
      "JOIN operation o ON o.id = m.operation_id "
      "WHERE o.type = ?1 AND m.category_id IS NOT NULL "
      "GROUP BY m.category_id ORDER BY MAX(o.id) DESC LIMIT ?2",
      [](const sqlite::Statement& row) -> core::Result<core::CategoryId> {
        return core::CategoryId(row.Column<std::int64_t>(0));
      },
      OperationTypeToText(type), limit);
}

core::Result<std::vector<core::LabelId>>
SqliteOperationRepository::RecentLabels(int limit) {
  core::Check(limit >= 0, "RecentLabels needs a limit >= 0");
  // Each label once, ordered by its newest operation; for one operation by
  // label id.
  return internal::QueryAll<core::LabelId>(
      *db_,
      "SELECT ol.label_id FROM operation_label ol "
      "JOIN label l ON l.id = ol.label_id WHERE l.archived = 0 "
      "GROUP BY ol.label_id "
      "ORDER BY MAX(ol.operation_id) DESC, ol.label_id LIMIT ?1",
      [](const sqlite::Statement& row) -> core::Result<core::LabelId> {
        return core::LabelId(row.Column<std::int64_t>(0));
      },
      limit);
}

core::Result<std::int64_t> SqliteOperationRepository::SumMovements(
    core::AccountId account_id,
    std::optional<std::chrono::year_month_day> up_to) {
  const std::optional<std::string> up_to_text = up_to.transform(DateToText);
  core::Result<sqlite::Statement> select = db_->Prepare(
      "SELECT COALESCE(SUM(m.amount_minor), 0) "
      "FROM movement m JOIN operation o ON o.id = m.operation_id "
      "WHERE m.account_id = ?1 AND (?2 IS NULL OR o.date <= ?2)",
      account_id.value(), up_to_text);
  if (!select) {
    return std::unexpected(std::move(select).error());
  }
  return select->Step().transform([&](bool /*has_row*/) {
    // SUM always returns exactly one row.
    return select->Column<std::int64_t>(0);
  });
}

core::Result<core::LowestBalance> SqliteOperationRepository::FindLowestBalance(
    core::AccountId account_id, std::chrono::year_month_day from,
    std::optional<std::chrono::year_month_day> before) {
  core::Check(!before.has_value() || *before > from,
              "FindLowestBalance needs before > from");
  const core::Result<std::int64_t> at_from = SumMovements(account_id, from);
  if (!at_from) {
    return std::unexpected(at_from.error());
  }
  core::LowestBalance lowest{.date = from, .minor_units = *at_from};

  // The balance at the end of each later day with movements: a running sum
  // of the daily totals over the whole history, then the lowest in range.
  core::Result<sqlite::Statement> select = db_->Prepare(
      R"sql(
        WITH days AS (
          SELECT o.date AS date, SUM(m.amount_minor) AS total
          FROM movement m JOIN operation o ON o.id = m.operation_id
          WHERE m.account_id = ?1
          GROUP BY o.date
        ),
        balances AS (
          SELECT date, SUM(total) OVER (ORDER BY date) AS balance FROM days
        )
        SELECT date, balance FROM balances
        WHERE date > ?2 AND (?3 IS NULL OR date < ?3)
        ORDER BY balance, date
        LIMIT 1
      )sql",
      account_id.value(), DateToText(from), before.transform(DateToText));
  if (!select) {
    return std::unexpected(std::move(select).error());
  }
  const core::Result<bool> has_row = select->Step();
  if (!has_row) {
    return std::unexpected(has_row.error());
  }
  if (!*has_row || select->Column<std::int64_t>(1) >= lowest.minor_units) {
    return lowest;
  }
  return DateFromText(select->Column<std::string>(0))
      .transform([&](std::chrono::year_month_day date) {
        return core::LowestBalance{
            .date = date,
            .minor_units = select->Column<std::int64_t>(1),
        };
      });
}

core::Result<std::vector<core::RefundedTotal>>
SqliteOperationRepository::SumRefunds(
    const std::vector<core::OperationId>& expense_ids) {
  if (expense_ids.empty()) {
    return std::vector<core::RefundedTotal>{};
  }
  // The ids go in as one JSON array, "[3,7,12]": json_each() turns it into
  // rows, so one prepared statement takes a list of any length.
  std::string ids = "[";
  for (const core::OperationId id : expense_ids) {
    if (ids.size() > 1) {
      ids += ',';
    }
    ids += std::to_string(id.value());
  }
  ids += ']';
  return internal::QueryAll<core::RefundedTotal>(
      *db_,
      "SELECT o.refund_of, SUM(m.amount_minor) "
      "FROM operation o JOIN movement m ON m.operation_id = o.id "
      "WHERE o.refund_of IN (SELECT value FROM json_each(?1)) "
      "GROUP BY o.refund_of ORDER BY o.refund_of",
      [](const sqlite::Statement& row) -> core::Result<core::RefundedTotal> {
        return core::RefundedTotal{
            .expense_id = core::OperationId(row.Column<std::int64_t>(0)),
            .minor_units = row.Column<std::int64_t>(1),
        };
      },
      ids);
}

core::Result<std::vector<core::CategorySum>>
SqliteOperationRepository::SumByCategory(const core::OperationFilter& filter) {
  // The movements of the matching operations that have a category; the
  // currency is their account's. A joint expense's shares are on debt
  // accounts with the same category, so they count too (ADR-0025).
  const std::string sql = std::format(
      "SELECT m.category_id, ac.currency, SUM(m.amount_minor) "
      "FROM operation o JOIN movement m ON m.operation_id = o.id "
      "JOIN account ac ON ac.id = m.account_id "
      "WHERE m.category_id IS NOT NULL AND {} "
      "GROUP BY m.category_id, ac.currency "
      "ORDER BY m.category_id, ac.currency",
      kFilterWhere);
  return std::apply(
      [&](const auto&... arguments) {
        return internal::QueryAll<core::CategorySum>(
            *db_, sql,
            [](const sqlite::Statement& row)
                -> core::Result<core::CategorySum> {
              return core::CurrencyCode::Parse(row.Column<std::string>(1))
                  .transform([&](core::CurrencyCode currency) {
                    return core::CategorySum{
                        .category_id =
                            core::CategoryId(row.Column<std::int64_t>(0)),
                        .currency = currency,
                        .minor_units = row.Column<std::int64_t>(2),
                    };
                  });
            },
            arguments...);
      },
      FilterArguments(filter));
}

}  // namespace mymoney::storage
