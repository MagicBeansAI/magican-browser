// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/snapshot_structure.h"

#include <algorithm>
#include <utility>

namespace magican::automation {

namespace {

// A fixed top-frame read that collects enumerated roles and no page text.
constexpr char16_t kStructureScript[] =
    uR"js(
    (() => {
      const roles = [];
      const fixed = {
        main: 'main', header: 'banner', footer: 'contentinfo',
        nav: 'navigation', a: 'link', button: 'button',
        h1: 'heading', h2: 'heading', h3: 'heading', h4: 'heading',
        h5: 'heading', h6: 'heading', ul: 'list', ol: 'list',
        article: 'article', table: 'table',
      };
      let node = document.documentElement;
      let depth = 0;
      let remaining = 1024;
      let clipped = false;
      while (node && remaining-- > 0 && roles.length < 128) {
        const skip = node.matches(
          '[hidden], [aria-hidden="true"], [data-private], [inert], ' +
          '[contenteditable], [role="textbox"], input, textarea, select, ' +
          'script, style, iframe, object, embed');
        const style = skip ? null : getComputedStyle(node);
        const visible = style && style.display !== 'none' &&
          style.visibility === 'visible' && style.contentVisibility !== 'hidden';
        if (visible && Object.hasOwn(fixed, node.localName))
          roles.push(fixed[node.localName]);
        if (visible && node.firstElementChild) {
          if (depth < 24) {
            node = node.firstElementChild;
            ++depth;
            continue;
          }
          clipped = true;
        }
        while (node && depth > 0 && !node.nextElementSibling) {
          node = node.parentElement;
          --depth;
        }
        node = depth > 0 ? node.nextElementSibling : null;
      }
      return { roles, truncated: clipped || node !== null };
    })()
  )js";

}  // namespace

std::u16string_view SnapshotStructureScript() {
  return kStructureScript;
}

std::optional<base::DictValue> DecodeSnapshotStructure(base::Value value) {
  if (!value.is_dict() || value.GetDict().size() != 2) {
    return std::nullopt;
  }
  auto& fields = value.GetDict();
  auto* roles = fields.FindList("roles");
  const auto truncated = fields.FindBool("truncated");
  constexpr std::string_view kAllowed[] = {
      "main",   "banner",  "contentinfo", "navigation", "link",
      "button", "heading", "list",        "article",    "table"};
  if (!roles || !truncated || roles->size() > 128 ||
      !std::ranges::all_of(*roles, [&](const base::Value& role) {
        return role.is_string() &&
               std::ranges::contains(kAllowed, role.GetString());
      })) {
    return std::nullopt;
  }
  base::DictValue result;
  result.Set("version", 1);
  result.Set("roles", std::move(*roles));
  result.Set("truncated", *truncated);
  return result;
}

}  // namespace magican::automation
