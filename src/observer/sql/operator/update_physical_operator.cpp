#include "sql/operator/update_physical_operator.h"

#include "common/log/log.h"
#include "storage/table/table.h"
#include "storage/trx/trx.h"

RC UpdatePhysicalOperator::open(Trx *trx)
{
  records_.clear();
  trx_ = trx;
  if (children_.empty()) {
    return RC::SUCCESS;
  }

  PhysicalOperator *child = children_[0].get();
  RC                rc    = child->open(trx);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to open child operator: %s", strrc(rc));
    return rc;
  }

  while (OB_SUCC(rc = child->next())) {
    Tuple *tuple = child->current_tuple();
    if (tuple == nullptr) {
      child->close();
      return RC::INTERNAL;
    }
    RowTuple *row_tuple = static_cast<RowTuple *>(tuple);
    const Record &record  = row_tuple->record();
    Record        record_copy;
    int           data_len = record.len() > 0 ? record.len() : table_->table_meta().record_size();
    rc = record_copy.copy_data(record.data(), data_len);
    if (OB_FAIL(rc)) {
      child->close();
      return rc;
    }
    record_copy.set_rid(record.rid());
    records_.emplace_back(std::move(record_copy));
  }
  child->close();
  if (rc != RC::RECORD_EOF) {
    return rc;
  }

  for (Record &old_record : records_) {
    Record new_record;
    rc = table_->make_updated_record(old_record, field_meta_, value_, new_record);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to make updated record. rc=%s", strrc(rc));
      return rc;
    }
    rc = trx_->update_record(table_, old_record, new_record);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to update record. rc=%s", strrc(rc));
      return rc;
    }
  }

  return RC::SUCCESS;
}

RC UpdatePhysicalOperator::next()
{
  return RC::RECORD_EOF;
}

RC UpdatePhysicalOperator::close()
{
  return RC::SUCCESS;
}
