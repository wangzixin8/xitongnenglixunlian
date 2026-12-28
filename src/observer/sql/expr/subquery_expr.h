#pragma once

#include "sql/expr/expression.h"
#include "sql/parser/parse_defs.h"
#include "sql/stmt/stmt.h"

class Db;
class SelectStmt;
class PhysicalOperator;
class Session;
class Table;

/**
 * @brief 子查询表达式。首次求值时构建并缓存执行计划，之后重复打开/关闭执行。
 */
class SubqueryExpr : public Expression
{
public:
  SubqueryExpr(Db *db, unique_ptr<Stmt> stmt, AttrType value_type);
  ~SubqueryExpr() override;

  static RC create(Db *db, SelectSqlNode &select_sql, const vector<Table *> &outer_tables,
      unique_ptr<SubqueryExpr> &subquery_expr);

  unique_ptr<Expression> copy() const override { return nullptr; }

  ExprType type() const override { return ExprType::SUBQUERY; }
  AttrType value_type() const override { return value_type_; }

  RC get_value(const Tuple &tuple, Value &value) const override;

  /**
   * @brief 执行子查询并返回所有结果行的第一列
   */
  RC execute(const Tuple &outer_tuple, vector<Value> &values) const;

private:
  RC build_plan() const;

private:
  Db                          *db_         = nullptr;
  mutable unique_ptr<Stmt>      stmt_;
  AttrType                      value_type_ = AttrType::UNDEFINED;
  mutable unique_ptr<PhysicalOperator> oper_;
  mutable Session              *session_    = nullptr;
};

/**
 * @brief IN / NOT IN 子查询表达式
 */
class InSubqueryExpr : public Expression
{
public:
  InSubqueryExpr(unique_ptr<Expression> left, unique_ptr<SubqueryExpr> subquery, bool negate)
      : left_(std::move(left)), subquery_(std::move(subquery)), negate_(negate)
  {}
  ~InSubqueryExpr() override = default;

  unique_ptr<Expression> copy() const override { return nullptr; }

  ExprType type() const override { return ExprType::IN_SUBQUERY; }
  AttrType value_type() const override { return AttrType::BOOLEANS; }

  RC get_value(const Tuple &tuple, Value &value) const override;

  unique_ptr<Expression> &left() { return left_; }
  SubqueryExpr           *subquery() { return subquery_.get(); }

private:
  unique_ptr<Expression>  left_;
  unique_ptr<SubqueryExpr> subquery_;
  bool                    negate_ = false;
};
