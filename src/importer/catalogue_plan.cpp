#include "importer/catalogue_plan.h"

#include <array>
#include <cstddef>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/category.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/validation.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {
namespace {

using core::CategoryKind;
using Kinds = std::set<CategoryKind>;  // kExpense sorts first

constexpr std::string_view kIncomeSuffix = " (income)";
// Deeper than this, the parent chain is broken (a cycle).
constexpr int kMaxDepth = 32;

std::unexpected<core::Error> PlanError(std::string message) {
  return core::MakeError(core::ErrorCode::kInvalidArgument,
                         "the backup: " + std::move(message));
}

std::string Trimmed(std::string_view name) {
  return std::string(core::TrimName(name));
}

// 1C keeps a currency's ISO 4217 numeric code; a currency outside ISO 4217
// has none and is known by its name (USDT).
std::optional<core::CurrencyCode> CurrencyOf(const OneCCurrency& currency) {
  static constexpr std::array<std::pair<std::string_view, core::CurrencyCode>,
                              4>
      kByNumber = {
          {
              {"643", core::CurrencyCode("RUB")},
              {"840", core::CurrencyCode("USD")},
              {"978", core::CurrencyCode("EUR")},
              {"398", core::CurrencyCode("KZT")},
          },
      };
  if (currency.code.empty()) {
    const core::Result<core::CurrencyCode> code =
        core::CurrencyCode::Parse(Trimmed(currency.name));
    return code ? std::optional(*code) : std::nullopt;
  }
  for (const auto& [number, code] : kByNumber) {
    if (number == Trimmed(currency.code)) {
      return code;
    }
  }
  return std::nullopt;
}

Kinds FlagKinds(const OneCCategory& category) {
  Kinds kinds;
  if (category.expense) {
    kinds.insert(CategoryKind::kExpense);
  }
  if (category.income) {
    kinds.insert(CategoryKind::kIncome);
  }
  return kinds;
}

// One future MyMoney category, before it is split by kind: a 1C item, a
// level-2 folder with everything below it, or the documents booked on a
// level-1 folder itself ("X (other)").
struct Node {
  std::string name;
  Kinds kinds;
  std::vector<OneCRef> members;  // the 1C categories that map to it
};

// A level-1 entry: a folder (a group of nodes) or an item at the root.
struct TopEntry {
  std::string name;
  bool is_folder = false;
  std::vector<Node> nodes;  // a folder's nodes; an item: just itself
};

// The 1C category tree with the kinds documents use each category with.
class CategoryTree {
 public:
  explicit CategoryTree(const OneCBackup& backup) {
    for (const OneCCategory& category : backup.categories) {
      by_ref_.emplace(category.ref, &category);
      children_[category.parent].push_back(&category);
    }
  }

  [[nodiscard]] const std::map<OneCRef, const OneCCategory*>& by_ref() const {
    return by_ref_;
  }

  // Records how the documents use the categories; an unknown one is an
  // error.
  [[nodiscard]] core::Status AddUses(const OneCBackup& backup) {
    std::map<OneCRef, const OneCOperation*> operations;
    for (const OneCOperation& operation : backup.operations) {
      operations.emplace(operation.ref, &operation);
    }
    for (const OneCOperation& operation : backup.operations) {
      if (operation.deleted || !operation.posted) {
        continue;
      }
      const auto basis = operations.find(operation.basis);
      const std::optional<CategoryKind> kind = CategoryKindOf(
          operation, basis == operations.end() ? nullptr : basis->second,
          by_ref_);
      if (!kind.has_value()) {
        continue;
      }
      if (!by_ref_.contains(operation.category)) {
        return PlanError(std::format(
            "the operation {} is on the category {}, which is not in the "
            "backup",
            operation.ref,
            operation.category.empty() ? "(none)" : operation.category));
      }
      uses_[operation.category].insert(*kind);
    }
    return {};
  }

  // The level-1 entries in the backup's order, or an error for a broken
  // tree.
  [[nodiscard]] core::Result<std::vector<TopEntry>> TopEntries(
      std::vector<std::string>& notes) const {
    for (const OneCCategory* category : by_ref_ | std::views::values) {
      if (!category->parent.empty() && !by_ref_.contains(category->parent)) {
        return PlanError(std::format("the category '{}' has an unknown parent",
                                     category->name));
      }
    }
    for (const OneCCategory* category : by_ref_ | std::views::values) {
      if (Depth(*category) > kMaxDepth) {
        return PlanError(std::format("the category '{}' is nested in a loop",
                                     category->name));
      }
    }
    std::vector<TopEntry> entries;
    for (const OneCCategory* top : Children("")) {
      TopEntry entry{
          .name = Trimmed(top->name),
          .is_folder = top->is_folder,
          .nodes = {},
      };
      if (top->is_folder) {
        AddFolderNodes(*top, entry, notes);
      } else {
        AddItemNode(*top, entry.nodes, notes);
      }
      entries.push_back(std::move(entry));
    }
    return entries;
  }

 private:
  [[nodiscard]] const std::vector<const OneCCategory*>& Children(
      const OneCRef& parent) const {
    static const std::vector<const OneCCategory*> kNone;
    const auto found = children_.find(parent);
    return found == children_.end() ? kNone : found->second;
  }

  [[nodiscard]] int Depth(const OneCCategory& category) const {
    int depth = 1;
    for (const OneCCategory* at = &category;
         !at->parent.empty() && depth <= kMaxDepth; ++depth) {
      at = by_ref_.at(at->parent);
    }
    return depth;
  }

  [[nodiscard]] Kinds Uses(const OneCRef& ref) const {
    const auto found = uses_.find(ref);
    return found == uses_.end() ? Kinds() : found->second;
  }

  void AddItemNode(const OneCCategory& item, std::vector<Node>& nodes,
                   std::vector<std::string>& notes) const {
    Kinds kinds = FlagKinds(item);
    kinds.insert_range(Uses(item.ref));
    if (kinds.empty()) {
      notes.push_back(std::format(
          "Category '{}' is neither for expenses nor for incomes and no "
          "document uses it: not imported",
          Trimmed(item.name)));
      return;
    }
    nodes.push_back({
        .name = Trimmed(item.name),
        .kinds = std::move(kinds),
        .members = {item.ref},
    });
  }

  // Everything below `folder`, level by level.
  void CollectBelow(const OneCCategory& folder,
                    std::vector<const OneCCategory*>& below) const {
    below = Children(folder.ref);
    for (std::size_t i = 0; i < below.size(); ++i) {
      below.append_range(Children(below.at(i)->ref));
    }
  }

  // A level-2 folder: one category with everything below it.
  void AddMergedNode(const OneCCategory& folder, std::vector<Node>& nodes,
                     std::vector<std::string>& notes) const {
    Node node{
        .name = Trimmed(folder.name),
        .kinds = Uses(folder.ref),
        .members = {folder.ref},
    };
    std::vector<const OneCCategory*> below;
    CollectBelow(folder, below);
    std::string names;
    for (const OneCCategory* category : below) {
      node.members.push_back(category->ref);
      node.kinds.insert_range(Uses(category->ref));
      if (!category->is_folder) {
        node.kinds.insert_range(FlagKinds(*category));
        names += std::format("{}'{}'", names.empty() ? "" : ", ",
                             Trimmed(category->name));
      }
    }
    if (node.kinds.empty()) {
      notes.push_back(std::format(
          "Folder '{}' has no categories and no document uses it: not "
          "imported",
          node.name));
      return;
    }
    if (!names.empty()) {
      notes.push_back(
          std::format("Folder '{}' became one category with the categories "
                      "in it: {}",
                      node.name, names));
    }
    nodes.push_back(std::move(node));
  }

  void AddFolderNodes(const OneCCategory& top, TopEntry& entry,
                      std::vector<std::string>& notes) const {
    for (const OneCCategory* child : Children(top.ref)) {
      if (child->is_folder) {
        AddMergedNode(*child, entry.nodes, notes);
      } else {
        AddItemNode(*child, entry.nodes, notes);
      }
    }
    if (Kinds direct = Uses(top.ref); !direct.empty()) {
      std::string name = std::format("{} (other)", entry.name);
      notes.push_back(std::format(
          "Documents on the folder '{}' itself go to the category '{}'",
          entry.name, name));
      entry.nodes.push_back({
          .name = std::move(name),
          .kinds = std::move(direct),
          .members = {top.ref},
      });
    }
  }

  std::map<OneCRef, const OneCCategory*> by_ref_;
  std::map<OneCRef, std::vector<const OneCCategory*>> children_;
  std::map<OneCRef, Kinds> uses_;
};

// The name of one kind's part: "X" for expenses or a single kind,
// "X (income)" for the income part of an entry with both kinds.
std::string PartName(std::string_view name, const Kinds& kinds,
                     CategoryKind kind) {
  return kinds.size() > 1 && kind == CategoryKind::kIncome
             ? std::string(name) + std::string(kIncomeSuffix)
             : std::string(name);
}

// Builds CataloguePlan::categories with unique names: the three special
// categories, groups and root categories claim their names first; a
// category in a group whose name is taken gets the group's name added.
class CategoryPlanner {
 public:
  explicit CategoryPlanner(CataloguePlan& plan) : plan_(&plan) {}

  [[nodiscard]] core::Status Plan(const std::vector<TopEntry>& entries) {
    plan_->opening_balance =
        AddSpecial("Opening balance", CategoryKind::kIncome);
    plan_->debt_written_off =
        AddSpecial("Debt written off", CategoryKind::kExpense);
    plan_->debt_credited = AddSpecial("Debt credited", CategoryKind::kIncome);
    // First pass: groups and root categories, so their names are theirs.
    std::vector<std::map<CategoryKind, std::size_t>> groups;
    for (const TopEntry& entry : entries) {
      groups.emplace_back();
      core::Status status = entry.is_folder ? AddGroups(entry, groups.back())
                                            : AddRootCategories(entry);
      if (!status) {
        return status;
      }
    }
    // Second pass: the categories in groups.
    for (std::size_t i = 0; i < entries.size(); ++i) {
      if (!entries.at(i).is_folder) {
        continue;
      }
      for (const Node& node : entries.at(i).nodes) {
        if (core::Status status = AddGroupCategories(node, groups.at(i));
            !status) {
          return status;
        }
      }
    }
    return {};
  }

 private:
  std::size_t Add(PlannedCategory category) {
    taken_.insert(category.name);
    plan_->categories.push_back(std::move(category));
    return plan_->categories.size() - 1;
  }

  std::size_t AddSpecial(std::string_view name, CategoryKind kind) {
    return Add({
        .name = std::string(name),
        .kind = kind,
        .is_group = false,
        .group = std::nullopt,
    });
  }

  void Map(const Node& node, CategoryKind kind, std::size_t index) {
    for (const OneCRef& member : node.members) {
      plan_->category_of[{member, kind}] = index;
    }
  }

  // A root name must be free: there is no group name to add.
  [[nodiscard]] core::Status Claim(const std::string& name) const {
    if (taken_.contains(name)) {
      return PlanError(std::format(
          "the name '{}' is used twice at the top level of the categories",
          name));
    }
    return {};
  }

  void NoteSplit(std::string_view what, std::string_view name,
                 const Kinds& kinds) {
    if (kinds.size() > 1) {
      plan_->notes.push_back(std::format(
          "{} '{}' has both expenses and incomes: split into '{}' and '{}'",
          what, name, name, PartName(name, kinds, CategoryKind::kIncome)));
    }
  }

  [[nodiscard]] core::Status AddGroups(
      const TopEntry& entry, std::map<CategoryKind, std::size_t>& groups) {
    Kinds kinds;
    for (const Node& node : entry.nodes) {
      kinds.insert_range(node.kinds);
    }
    if (kinds.empty()) {
      plan_->notes.push_back(std::format(
          "Folder '{}' has no categories and no document uses it: not "
          "imported",
          entry.name));
      return {};
    }
    NoteSplit("Group", entry.name, kinds);
    for (const CategoryKind kind : kinds) {
      std::string name = PartName(entry.name, kinds, kind);
      if (core::Status status = Claim(name); !status) {
        return status;
      }
      groups[kind] = Add({
          .name = std::move(name),
          .kind = kind,
          .is_group = true,
          .group = std::nullopt,
      });
    }
    return {};
  }

  [[nodiscard]] core::Status AddRootCategories(const TopEntry& entry) {
    for (const Node& node : entry.nodes) {
      NoteSplit("Category", node.name, node.kinds);
      for (const CategoryKind kind : node.kinds) {
        std::string name = PartName(node.name, node.kinds, kind);
        if (core::Status status = Claim(name); !status) {
          return status;
        }
        Map(node, kind,
            Add({
                .name = std::move(name),
                .kind = kind,
                .is_group = false,
                .group = std::nullopt,
            }));
      }
    }
    return {};
  }

  [[nodiscard]] core::Status AddGroupCategories(
      const Node& node, const std::map<CategoryKind, std::size_t>& groups) {
    NoteSplit("Category", node.name, node.kinds);
    for (const CategoryKind kind : node.kinds) {
      const std::size_t group = groups.at(kind);
      std::string name = PartName(node.name, node.kinds, kind);
      if (taken_.contains(name)) {
        std::string renamed =
            std::format("{} ({})", name, plan_->categories.at(group).name);
        if (taken_.contains(renamed)) {
          return PlanError(
              std::format("the category names '{}' and '{}' are both taken",
                          name, renamed));
        }
        plan_->notes.push_back(std::format(
            "Category '{}' in '{}' is renamed '{}': the name is taken", name,
            plan_->categories.at(group).name, renamed));
        name = std::move(renamed);
      }
      Map(node, kind,
          Add({
              .name = std::move(name),
              .kind = kind,
              .is_group = false,
              .group = group,
          }));
    }
    return {};
  }

  CataloguePlan* plan_;
  std::set<std::string, std::less<>> taken_;
};

core::Status PlanCurrencies(const OneCBackup& backup, CataloguePlan& plan) {
  std::set<OneCRef> used;
  for (const OneCWallet& wallet : backup.wallets) {
    used.insert(wallet.currency);
  }
  for (const OneCOperation& operation : backup.operations) {
    if (!operation.deleted && operation.posted && !operation.currency.empty()) {
      used.insert(operation.currency);
    }
  }
  for (const OneCCurrency& currency : backup.currencies) {
    if (!used.contains(currency.ref)) {
      continue;
    }
    const std::optional<core::CurrencyCode> code = CurrencyOf(currency);
    if (!code.has_value()) {
      return PlanError(std::format("the currency '{}' (code '{}') is not known",
                                   currency.name, currency.code));
    }
    plan.currencies.emplace(currency.ref, *code);
  }
  for (const OneCRef& ref : used) {
    if (!plan.currencies.contains(ref)) {
      return PlanError(
          std::format("the currency {} is not in the backup", ref));
    }
  }
  return {};
}

core::Status PlanAccounts(const OneCBackup& backup, CataloguePlan& plan) {
  std::set<std::string, std::less<>> names;
  for (const OneCWallet& wallet : backup.wallets) {
    std::string name = Trimmed(wallet.name);
    if (!names.insert(name).second) {
      return PlanError(std::format("two wallets are named '{}'", name));
    }
    const bool unused = !wallet.expenses && !wallet.incomes &&
                        !wallet.transfers && !wallet.debts;
    if (unused || wallet.deleted) {
      plan.notes.push_back(
          std::format("Wallet '{}' is archived: {}", name,
                      wallet.deleted ? "it is marked for deletion"
                                     : "it is offered for no operation type"));
    }
    plan.accounts.push_back({
        .wallet = wallet.ref,
        .name = std::move(name),
        .currency = plan.currencies.at(wallet.currency),
        .archive = unused || wallet.deleted,
    });
  }
  return {};
}

core::Result<std::vector<PlannedNamedItem>> PlanNamed(
    const std::vector<OneCNamedItem>& items, std::string_view what) {
  std::vector<PlannedNamedItem> planned;
  std::set<std::string, std::less<>> names;
  for (const OneCNamedItem& item : items) {
    std::string name = Trimmed(item.name);
    if (!names.insert(name).second) {
      return PlanError(std::format("two {} are named '{}'", what, name));
    }
    planned.push_back({.ref = item.ref, .name = std::move(name)});
  }
  return planned;
}

}  // namespace

namespace {

// CategoryKindOf() for every type but a Сторно.
std::optional<CategoryKind> OwnCategoryKind(
    const OneCOperation& operation,
    const std::map<OneCRef, const OneCCategory*>& categories) {
  const bool negative = operation.amount.hundredths < 0;
  switch (operation.type) {
    case OneCOperationType::kExpense:
      return CategoryKind::kExpense;
    case OneCOperationType::kIncome: {
      const auto category = categories.find(operation.category);
      const bool expense_only = category != categories.end() &&
                                category->second->expense &&
                                !category->second->income;
      return expense_only ? CategoryKind::kExpense : CategoryKind::kIncome;
    }
    case OneCOperationType::kReversal:
      return CategoryKind::kExpense;
    case OneCOperationType::kDebt:
      if (operation.category.empty()) {
        return std::nullopt;
      }
      if (operation.debt_type == OneCDebtType::kWriteOff) {
        return negative ? CategoryKind::kIncome : CategoryKind::kExpense;
      }
      if (operation.debt_type == OneCDebtType::kAccrual) {
        return negative ? CategoryKind::kExpense : CategoryKind::kIncome;
      }
      return std::nullopt;
    case OneCOperationType::kTransfer:
      return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace

std::optional<CategoryKind> CategoryKindOf(
    const OneCOperation& operation, const OneCOperation* basis,
    const std::map<OneCRef, const OneCCategory*>& categories) {
  if (operation.type != OneCOperationType::kReversal) {
    return OwnCategoryKind(operation, categories);
  }
  // As 1C, a Сторно without its Основание undoes an expense.
  return basis == nullptr ? CategoryKind::kExpense
                          : OwnCategoryKind(*basis, categories);
}

core::Result<CataloguePlan> PlanCatalogues(const OneCBackup& backup) {
  CataloguePlan plan;
  if (core::Status status = PlanCurrencies(backup, plan).and_then([&] {
        return PlanAccounts(backup, plan);
      });
      !status) {
    return std::unexpected(std::move(status).error());
  }

  CategoryTree tree(backup);
  if (core::Status status = tree.AddUses(backup); !status) {
    return std::unexpected(std::move(status).error());
  }
  const core::Result<std::vector<TopEntry>> entries =
      tree.TopEntries(plan.notes);
  if (!entries) {
    return std::unexpected(entries.error());
  }
  if (core::Status status = CategoryPlanner(plan).Plan(*entries); !status) {
    return std::unexpected(std::move(status).error());
  }

  core::Result<std::vector<PlannedNamedItem>> people =
      PlanNamed(backup.people, "people");
  core::Result<std::vector<PlannedNamedItem>> labels =
      PlanNamed(backup.labels, "labels");
  if (!people || !labels) {
    return std::unexpected(!people ? people.error() : labels.error());
  }
  plan.people = std::move(*people);
  plan.labels = std::move(*labels);
  return plan;
}

}  // namespace mymoney::importer
