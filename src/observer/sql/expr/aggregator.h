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
// Created by Wangyunlai on 2024/05/29.
//

#pragma once

#include "common/value.h"
#include "common/sys/rc.h"

class Aggregator
{
public:
  virtual ~Aggregator() = default;

  virtual RC accumulate(const Value &value) = 0;
  virtual RC evaluate(Value &result)        = 0;

protected:
  Value value_;
};

class SumAggregator : public Aggregator
{
public:
  explicit SumAggregator(AttrType child_type) : child_type_(child_type) {}
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  AttrType child_type_ = AttrType::UNDEFINED;
};

class CountAggregator : public Aggregator
{
public:
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  int count_ = 0;
};

class AvgAggregator : public Aggregator
{
public:
  explicit AvgAggregator(AttrType child_type) : child_type_(child_type) {}
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  AttrType child_type_ = AttrType::UNDEFINED;
  double   sum_        = 0.0;
  int      count_      = 0;
};

class MaxAggregator : public Aggregator
{
public:
  explicit MaxAggregator(AttrType child_type) : child_type_(child_type) {}
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  AttrType child_type_ = AttrType::UNDEFINED;
  bool     has_value_  = false;
};

class MinAggregator : public Aggregator
{
public:
  explicit MinAggregator(AttrType child_type) : child_type_(child_type) {}
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  AttrType child_type_ = AttrType::UNDEFINED;
  bool     has_value_  = false;
};
