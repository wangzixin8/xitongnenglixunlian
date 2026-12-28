#pragma once

#include "common/sys/rc.h"

class Tuple;
class TupleCellSpec;
class Value;

/**
 * @brief 保存子查询执行时外层查询的当前行，用于相关子查询的字段回溯查找
 */
class OuterTupleContext
{
public:
  static void push(const Tuple *tuple);
  static void pop();
  static RC   find_cell(const TupleCellSpec &spec, Value &value);
};
