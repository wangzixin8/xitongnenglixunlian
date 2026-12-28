/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2022/5/22.
//

#include "sql/stmt/filter_stmt.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "common/sys/rc.h"
#include "sql/expr/subquery_expr.h"
#include "storage/db/db.h"
#include "storage/table/table.h"

FilterStmt::~FilterStmt()
{
  for (FilterUnit *unit : filter_units_) {
    delete unit;
  }
  filter_units_.clear();
}

static RC get_table_and_field(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const RelAttrSqlNode &attr, Table *&table, const FieldMeta *&field, const vector<Table *> *outer_tables)
{
  table = nullptr;
  if (common::is_blank(attr.relation_name.c_str())) {
    table = default_table;
  } else if (tables != nullptr) {
    auto iter = tables->find(attr.relation_name);
    if (iter != tables->end()) {
      table = iter->second;
    } else if (outer_tables != nullptr) {
      for (Table *outer_table : *outer_tables) {
        if (0 == strcasecmp(outer_table->name(), attr.relation_name.c_str())) {
          table = outer_table;
          break;
        }
      }
    }
  } else {
    table = db->find_table(attr.relation_name.c_str());
  }
  if (nullptr == table) {
    LOG_WARN("No such table: attr.relation_name: %s", attr.relation_name.c_str());
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }

  field = table->table_meta().field(attr.attribute_name.c_str());
  if (field == nullptr && common::is_blank(attr.relation_name.c_str()) && outer_tables != nullptr) {
    // 相关子查询：当前查询的表中没有该字段时，尝试从外层查询中解析未限定的字段
    Table *outer_match = nullptr;
    const FieldMeta *outer_field = nullptr;
    for (Table *outer_table : *outer_tables) {
      const FieldMeta *candidate = outer_table->table_meta().field(attr.attribute_name.c_str());
      if (candidate != nullptr) {
        if (outer_match != nullptr) {
          LOG_WARN("ambiguous outer field: %s", attr.attribute_name.c_str());
          table = nullptr;
          return RC::SCHEMA_FIELD_MISSING;
        }
        outer_match = outer_table;
        outer_field = candidate;
      }
    }
    if (outer_match != nullptr) {
      table = outer_match;
      field = outer_field;
    }
  }
  if (nullptr == field) {
    LOG_WARN("no such field in table: table %s, field %s", table->name(), attr.attribute_name.c_str());
    table = nullptr;
    return RC::SCHEMA_FIELD_NOT_EXIST;
  }

  return RC::SUCCESS;
}

static RC align_expression_types(unique_ptr<Expression> &left, unique_ptr<Expression> &right)
{
  auto is_null_literal = [](const unique_ptr<Expression> &expr) {
    if (expr->type() != ExprType::VALUE) {
      return false;
    }
    return static_cast<const ValueExpr *>(expr.get())->get_value().is_null();
  };
  if (is_null_literal(left) || is_null_literal(right)) {
    return RC::SUCCESS;
  }
  AttrType left_type  = left->value_type();
  AttrType right_type = right->value_type();
  if (left_type == right_type) {
    return RC::SUCCESS;
  }
  int left_to_right  = DataType::type_instance(left_type)->cast_cost(right_type);
  int right_to_left  = DataType::type_instance(right_type)->cast_cost(left_type);
  if (left_to_right <= right_to_left && left_to_right != INT32_MAX) {
    left = make_unique<CastExpr>(std::move(left), right_type);
    return RC::SUCCESS;
  }
  if (right_to_left < left_to_right && right_to_left != INT32_MAX) {
    right = make_unique<CastExpr>(std::move(right), left_type);
    return RC::SUCCESS;
  }
  return RC::UNSUPPORTED;
}

static RC create_operand_expression(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const vector<Table *> *outer_tables, const ConditionSqlNode &condition, bool left,
    const vector<Table *> &subquery_outer_tables, unique_ptr<Expression> &expression)
{
  const bool is_subquery = left ? condition.left_is_subquery : condition.right_is_subquery;
  const bool is_attr     = left ? condition.left_is_attr : condition.right_is_attr;
  if (is_subquery) {
    shared_ptr<SelectSqlNode> subquery_sql =
        left ? condition.left_subquery : condition.right_subquery;
    if (!subquery_sql) {
      LOG_WARN("subquery condition missing subquery");
      return RC::INVALID_ARGUMENT;
    }
    unique_ptr<SubqueryExpr> subquery_expr;
    RC                       rc = SubqueryExpr::create(db, *subquery_sql, subquery_outer_tables, subquery_expr);
    if (OB_FAIL(rc)) {
      return rc;
    }
    expression = std::move(subquery_expr);
    return RC::SUCCESS;
  }

  if (is_attr) {
    Table                 *table = nullptr;
    const FieldMeta       *field = nullptr;
    const RelAttrSqlNode  &attr  = left ? condition.left_attr : condition.right_attr;
    RC rc = get_table_and_field(db, default_table, tables, attr, table, field, outer_tables);
    if (OB_FAIL(rc)) {
      return rc;
    }
    expression = make_unique<FieldExpr>(Field(table, field));
  } else {
    const Value &value = left ? condition.left_value : condition.right_value;
    expression = make_unique<ValueExpr>(value);
  }
  return RC::SUCCESS;
}

static RC create_special_condition(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const vector<Table *> *outer_tables, const ConditionSqlNode &condition,
    vector<unique_ptr<Expression>> &bound_expressions)
{
  vector<Table *> subquery_outer_tables;
  if (tables != nullptr) {
    for (auto &table_entry : *tables) {
      subquery_outer_tables.push_back(table_entry.second);
    }
  }
  if (outer_tables != nullptr) {
    subquery_outer_tables.insert(subquery_outer_tables.end(), outer_tables->begin(), outer_tables->end());
  }

  if (condition.is_null_check) {
    unique_ptr<Expression> left_expr;
    RC rc = create_operand_expression(
        db, default_table, tables, outer_tables, condition, true, subquery_outer_tables, left_expr);
    if (OB_FAIL(rc)) {
      return rc;
    }
    bound_expressions.push_back(make_unique<IsNullExpr>(std::move(left_expr), condition.is_not_null));
    return RC::SUCCESS;
  }

  unique_ptr<Expression> left_expr;
  unique_ptr<Expression> right_expr;
  RC rc = create_operand_expression(
      db, default_table, tables, outer_tables, condition, true, subquery_outer_tables, left_expr);
  if (OB_FAIL(rc)) {
    return rc;
  }
  rc = create_operand_expression(
      db, default_table, tables, outer_tables, condition, false, subquery_outer_tables, right_expr);
  if (OB_FAIL(rc)) {
    return rc;
  }

  if (condition.in_op != 0) {
    if (right_expr->type() != ExprType::SUBQUERY) {
      return RC::INVALID_ARGUMENT;
    }
    unique_ptr<SubqueryExpr> subquery_expr(static_cast<SubqueryExpr *>(right_expr.release()));
    AttrType left_type = left_expr->value_type();
    AttrType sub_type  = subquery_expr->value_type();
    if (left_type != sub_type && !(is_numerical_type(left_type) && is_numerical_type(sub_type))) {
      LOG_WARN("unsupported IN type. left=%s, subquery=%s",
          attr_type_to_string(left_type), attr_type_to_string(sub_type));
      return RC::UNSUPPORTED;
    }
    bound_expressions.push_back(
        make_unique<InSubqueryExpr>(std::move(left_expr), std::move(subquery_expr), condition.in_op == 2));
    return RC::SUCCESS;
  }

  rc = align_expression_types(left_expr, right_expr);
  if (OB_FAIL(rc)) {
    LOG_WARN("unsupported comparison types. left=%s, right=%s",
        attr_type_to_string(left_expr->value_type()), attr_type_to_string(right_expr->value_type()));
    return rc;
  }
  ComparisonExpr *cmp_expr = new ComparisonExpr(condition.comp, std::move(left_expr), std::move(right_expr));
  bound_expressions.emplace_back(cmp_expr);
  return RC::SUCCESS;
}

RC FilterStmt::create(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const ConditionSqlNode *conditions, int condition_num, FilterStmt *&stmt, const vector<Table *> *outer_tables)
{
  RC rc = RC::SUCCESS;
  stmt  = nullptr;

  FilterStmt *tmp_stmt = new FilterStmt();
  for (int i = 0; i < condition_num; i++) {
    const ConditionSqlNode &condition = conditions[i];
    if (condition.is_null_check || condition.in_op != 0 || condition.left_is_subquery ||
        condition.right_is_subquery) {
      rc = create_special_condition(
          db, default_table, tables, outer_tables, condition, tmp_stmt->bound_expressions_);
      if (OB_FAIL(rc)) {
        delete tmp_stmt;
        LOG_WARN("failed to create special condition. condition index=%d", i);
        return rc;
      }
      continue;
    }

    FilterUnit *filter_unit = nullptr;
    rc = create_filter_unit(db, default_table, tables, condition, filter_unit, outer_tables);
    if (rc != RC::SUCCESS) {
      delete tmp_stmt;
      LOG_WARN("failed to create filter unit. condition index=%d", i);
      return rc;
    }
    tmp_stmt->filter_units_.push_back(filter_unit);
  }

  stmt = tmp_stmt;
  return rc;
}

RC FilterStmt::create_filter_unit(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const ConditionSqlNode &condition, FilterUnit *&filter_unit, const vector<Table *> *outer_tables)
{
  RC rc = RC::SUCCESS;

  CompOp comp = condition.comp;
  if (comp < EQUAL_TO || comp >= NO_OP) {
    LOG_WARN("invalid compare operator : %d", comp);
    return RC::INVALID_ARGUMENT;
  }

  filter_unit = new FilterUnit;

  if (condition.left_is_attr) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    rc                     = get_table_and_field(db, default_table, tables, condition.left_attr, table, field, outer_tables);
    if (rc != RC::SUCCESS) {
      LOG_WARN("cannot find attr");
      delete filter_unit;
      filter_unit = nullptr;
      return rc;
    }
    FilterObj filter_obj;
    filter_obj.init_attr(Field(table, field));
    filter_unit->set_left(filter_obj);
  } else {
    FilterObj filter_obj;
    filter_obj.init_value(condition.left_value);
    filter_unit->set_left(filter_obj);
  }

  if (condition.right_is_attr) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    rc                     = get_table_and_field(db, default_table, tables, condition.right_attr, table, field, outer_tables);
    if (rc != RC::SUCCESS) {
      LOG_WARN("cannot find attr");
      delete filter_unit;
      filter_unit = nullptr;
      return rc;
    }
    FilterObj filter_obj;
    filter_obj.init_attr(Field(table, field));
    filter_unit->set_right(filter_obj);
  } else {
    FilterObj filter_obj;
    filter_obj.init_value(condition.right_value);
    filter_unit->set_right(filter_obj);
  }

  filter_unit->set_comp(comp);

  return rc;
}
