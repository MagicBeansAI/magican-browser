// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/evaluate_params.h"

#include <string>

#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

// Cases copied from magicutor/extension/runtime_evaluate.test.cjs.
namespace magican::automation {
namespace {

base::DictValue Prepared(const std::string& expression) {
  base::DictValue params;
  params.Set("expression", expression);
  params.Set("returnByValue", true);
  return PrepareEvaluateParams(params);
}

TEST(MagicanEvaluateParamsTest, DeclaringInsideAFunctionUsesReplMode) {
  const std::string expression =
      "JSON.stringify((()=>{const t=document.body?.innerText||'';return "
      "{text:t}})())";
  base::DictValue result = Prepared(expression);
  EXPECT_EQ(expression, *result.FindString("expression"));
  EXPECT_EQ(true, result.FindBool("replMode"));
  EXPECT_EQ(true, result.FindBool("awaitPromise"));
  EXPECT_EQ(true, result.FindBool("returnByValue"));
}

TEST(MagicanEvaluateParamsTest, TopLevelDeclarationsAndAwaitUseReplMode) {
  for (const char* expression :
       {"const a = 1; a + 1", "let rows = [...document.rows]; rows.length",
        "class A {}; new A()", "await fetch(\"/x\").then(r => r.status)"}) {
    base::DictValue result = Prepared(expression);
    EXPECT_EQ(expression, *result.FindString("expression"));
    EXPECT_EQ(true, result.FindBool("replMode")) << expression;
    EXPECT_EQ(true, result.FindBool("awaitPromise")) << expression;
  }
}

TEST(MagicanEvaluateParamsTest, PlainExpressionsAndIifesAreLeftAlone) {
  for (const char* expression :
       {"1 + 1", "document.title", "(()=>{const t=1;return t})()",
        "(async () => { const r = await fetch(\"/x\"); return r.status })()",
        "(function(){ const a = 1; return a })()"}) {
    base::DictValue params;
    params.Set("expression", expression);
    params.Set("returnByValue", true);
    EXPECT_EQ(params, PrepareEvaluateParams(params)) << expression;
  }
}

TEST(MagicanEvaluateParamsTest, AnIifeThatAwaitsIsMadeAsync) {
  struct {
    const char* in;
    const char* out;
  } cases[] = {
      {"(function(){ return await p })()",
       "(async function(){ return await p })()"},
      {"(() => { return await p })()", "(async () => { return await p })()"},
      {"(async function(){ return await p })()",
       "(async function(){ return await p })()"},
  };
  for (const auto& c : cases) {
    base::DictValue result = Prepared(c.in);
    EXPECT_EQ(c.out, *result.FindString("expression")) << c.in;
    EXPECT_EQ(true, result.FindBool("awaitPromise")) << c.in;
    EXPECT_FALSE(result.FindBool("replMode").has_value()) << c.in;
  }
}

TEST(MagicanEvaluateParamsTest, MissingExpressionIsUntouched) {
  base::DictValue params;
  params.Set("contextId", 3);
  EXPECT_EQ(params, PrepareEvaluateParams(params));
}

}  // namespace
}  // namespace magican::automation
