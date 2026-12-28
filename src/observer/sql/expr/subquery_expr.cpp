#include "sql/expr/subquery_expr.h"

#include "common/log/log.h"
#include "session/session.h"
#include "sql/expr/outer_tuple_context.h"
#include "sql/optimizer/logical_plan_generator.h"
#include "sql/optimizer/physical_plan_generator.h"
#include "sql/operator/logical_operator.h"
#include "sql/operator/physical_operator.h"
#include "sql/stmt/select_stmt.h"
#include "storage/table/table.h"

SubqueryExpr::SubqueryExpr(Db *db, unique_ptr<Stmt> stmt, AttrType value_type)
    : db_(db), stmt_(std::move(stmt)), value_type_(value_type)
{}

SubqueryExpr::~SubqueryExpr()
{
  if (oper_ != nullptr) {
    oper_->close();
    oper_.reset();
  }
}

RC SubqueryExpr::create(Db *db, SelectSqlNode &select_sql, const vector<Table *> &outer_tables,
    unique_ptr<SubqueryExpr> &subquery_expr)
{
  Stmt *stmt = nullptr;
  RC    rc   = SelectStmt::create(db, select_sql, stmt, &outer_tables);
  if (OB_FAIL(rc)) {
    return rc;
  }
  SelectStmt *select_stmt = static_cast<SelectStmt *>(stmt);
  if (select_stmt->query_expressions().size() != 1) {
    LOG_WARN("subquery must return exactly one column, got %d", static_cast<int>(select_stmt->query_expressions().size()));
    delete stmt;
    return RC::INVALID_ARGUMENT;
  }
  AttrType value_type = select_stmt->query_expressions()[0]->value_type();
  subquery_expr = make_unique<SubqueryExpr>(db, unique_ptr<Stmt>(stmt), value_type);
  return RC::SUCCESS;
}

RC SubqueryExpr::build_plan() const
{
  if (oper_ != nullptr) {
    return RC::SUCCESS;
  }
  Session *session = Session::current_session();
  if (session == nullptr) {
    LOG_WARN("no current session while building subquery plan");
    return RC::INTERNAL;
  }
  LogicalPlanGenerator lpg;
  unique_ptr<LogicalOperator> logical_oper;
  RC rc = lpg.create(stmt_.get(), logical_oper);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create subquery logical plan. rc=%s", strrc(rc));
    return rc;
  }

  PhysicalPlanGenerator ppg;
  rc = ppg.create(*logical_oper, oper_, session);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create subquery physical plan. rc=%s", strrc(rc));
    return rc;
  }
  session_ = session;
  return RC::SUCCESS;
}

RC SubqueryExpr::execute(const Tuple &outer_tuple, vector<Value> &values) const
{
  values.clear();
  RC rc = build_plan();
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (oper_ == nullptr) {
    return RC::INTERNAL;
  }

  Session *session = session_ != nullptr ? session_ : Session::current_session();
  if (session == nullptr) {
    return RC::INTERNAL;
  }
  Trx *trx = session->current_trx();
  if (trx == nullptr) {
    return RC::INTERNAL;
  }

  struct OuterGuard
  {
    explicit OuterGuard(const Tuple *tuple) { OuterTupleContext::push(tuple); }
    ~OuterGuard() { OuterTupleContext::pop(); }
  } guard(&outer_tuple);

  rc = oper_->open(trx);
  if (OB_FAIL(rc)) {
    return rc;
  }

  rc = RC::SUCCESS;
  while ((rc = oper_->next()) == RC::SUCCESS) {
    Tuple *tuple = oper_->current_tuple();
    if (tuple == nullptr) {
      rc = RC::INTERNAL;
      break;
    }
    Value value;
    rc = tuple->cell_at(0, value);
    if (OB_FAIL(rc)) {
      break;
    }
    values.push_back(value);
  }
  RC close_rc = oper_->close();
  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }
  if (OB_FAIL(rc)) {
    return rc;
  }
  return close_rc;
}

RC SubqueryExpr::get_value(const Tuple &tuple, Value &value) const
{
  vector<Value> values;
  RC            rc = execute(tuple, values);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (values.empty()) {
    value.set_null(value_type_);
    return RC::SUCCESS;
  }
  if (values.size() > 1) {
    LOG_WARN("scalar subquery returned more than one row: %d", static_cast<int>(values.size()));
    return RC::INVALID_ARGUMENT;
  }
  value = values[0];
  return RC::SUCCESS;
}

RC InSubqueryExpr::get_value(const Tuple &tuple, Value &value) const
{
  Value left_value;
  RC    rc = left_->get_value(tuple, left_value);
  if (OB_FAIL(rc)) {
    return rc;
  }
  vector<Value> values;
  rc = subquery_->execute(tuple, values);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (left_value.is_null()) {
    value.set_boolean(false);
    return RC::SUCCESS;
  }

  bool found    = false;
  bool has_null = false;
  for (const Value &sub_value : values) {
    if (sub_value.is_null()) {
      has_null = true;
      continue;
    }
    if (left_value.compare(sub_value) == 0) {
      found = true;
      break;
    }
  }
  bool result = negate_ ? (!found && !has_null) : found;
  value.set_boolean(result);
  return RC::SUCCESS;
}
