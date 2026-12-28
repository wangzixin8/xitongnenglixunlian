#include "sql/expr/outer_tuple_context.h"
#include "sql/expr/tuple.h"

#include <vector>

namespace {
thread_local std::vector<const Tuple *> outer_tuples;
}

void OuterTupleContext::push(const Tuple *tuple)
{
  outer_tuples.push_back(tuple);
}

void OuterTupleContext::pop()
{
  if (!outer_tuples.empty()) {
    outer_tuples.pop_back();
  }
}

RC OuterTupleContext::find_cell(const TupleCellSpec &spec, Value &value)
{
  for (auto iter = outer_tuples.rbegin(); iter != outer_tuples.rend(); ++iter) {
    if (*iter == nullptr) {
      continue;
    }
    RC rc = (*iter)->find_cell(spec, value);
    if (rc == RC::NOTFOUND) {
      continue;
    }
    return rc;
  }
  return RC::NOTFOUND;
}
