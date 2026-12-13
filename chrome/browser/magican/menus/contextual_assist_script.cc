// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/contextual_assist_script.h"

#include <string_view>

#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"

namespace magican::menus {

namespace {

// Verbatim from magicutor/extension/contextual_assist_context.js:2-325. Only
// the chrome.runtime.onMessage listener (:327-337) is left out: the browser
// calls the two functions directly.
constexpr std::string_view kHelpers = R"JS(
    const TEXT_INPUT_TYPES = new Set([
        '',
        'email',
        'number',
        'search',
        'tel',
        'text',
        'url'
    ]);
    const TEXTBOX_ROLES = new Set(['combobox', 'searchbox', 'textbox']);
    const SECURE_AUTOCOMPLETE_RE = /\b(current-password|new-password|one-time-code|password)\b/i;
    const SENSITIVE_FIELD_RE = /\b(password|passcode|passphrase|secret|token|api[-_\s]*key|apikey|access[-_\s]*key|private[-_\s]*key|ssh[-_\s]*key|client[-_\s]*secret|credential|bearer|oauth|refresh[-_\s]*token|recovery[-_\s]*code|mnemonic)\b/i;
    const SENSITIVE_CONTAINER_SELECTOR = [
        '[data-contextual-assist-exclude]',
        '[data-contextual-assist-private]',
        '[data-sensitive]',
        '[data-secret]',
        '[data-private]'
    ].join(',');
    const MAX_CONTEXT_TEXT_CHARS = 50000;

    function isHtmlInput(element) {
        return typeof HTMLInputElement !== 'undefined' && element instanceof HTMLInputElement;
    }

    function isHtmlTextArea(element) {
        return typeof HTMLTextAreaElement !== 'undefined' && element instanceof HTMLTextAreaElement;
    }

    function deepActiveElement(root = document) {
        let active = root.activeElement || null;
        while (active?.shadowRoot?.activeElement) {
            active = active.shadowRoot.activeElement;
        }
        return active;
    }

    function inputType(element) {
        return (element.getAttribute('type') || 'text').trim().toLowerCase();
    }

    function isDisabledOrReadonly(element) {
        return element.disabled === true
            || element.readOnly === true
            || element.getAttribute('aria-disabled') === 'true'
            || element.getAttribute('aria-readonly') === 'true';
    }

    function isSecureElement(element) {
        if (!element) return false;
        if (element.closest?.(SENSITIVE_CONTAINER_SELECTOR)) return true;
        if (isHtmlInput(element) && inputType(element) === 'password') return true;
        if (SECURE_AUTOCOMPLETE_RE.test(element.getAttribute?.('autocomplete') || '')) return true;
        return SENSITIVE_FIELD_RE.test(sensitiveFieldDescriptor(element));
    }

    function sensitiveFieldDescriptor(element) {
        const parts = [
            element.getAttribute?.('type'),
            element.getAttribute?.('name'),
            element.id,
            element.getAttribute?.('aria-label'),
            element.getAttribute?.('placeholder'),
            element.getAttribute?.('autocomplete'),
            element.getAttribute?.('role'),
            element.getAttribute?.('data-field'),
            element.getAttribute?.('data-name'),
            element.getAttribute?.('data-testid')
        ];

        if (isHtmlInput(element) || isHtmlTextArea(element)) {
            for (const label of Array.from(element.labels || [])) {
                parts.push(label.textContent || '');
            }
        }

        const labelledBy = element.getAttribute?.('aria-labelledby');
        if (labelledBy) {
            for (const id of labelledBy.split(/\s+/)) {
                const label = document.getElementById(id);
                if (label) parts.push(label.textContent || '');
            }
        }

        return parts.filter(Boolean).join(' ');
    }

    function isWritableElement(element) {
        if (!element || isDisabledOrReadonly(element) || isSecureElement(element)) {
            return false;
        }
        if (isHtmlTextArea(element)) return true;
        if (isHtmlInput(element)) return TEXT_INPUT_TYPES.has(inputType(element));
        if (element.isContentEditable) return true;

        const role = (element.getAttribute?.('role') || '').trim().toLowerCase();
        return TEXTBOX_ROLES.has(role);
    }

    function controlSelectionText(element) {
        if (!isHtmlInput(element) && !isHtmlTextArea(element)) return '';
        if (isSecureElement(element)) return '';
        try {
            if (
                typeof element.selectionStart === 'number'
                && typeof element.selectionEnd === 'number'
                && element.selectionEnd > element.selectionStart
            ) {
                return String(element.value || '').slice(element.selectionStart, element.selectionEnd);
            }
        } catch (_) {
            return '';
        }
        return '';
    }

    function pageSelectionText() {
        try {
            const selection = window.getSelection?.();
            if (!selection || selection.rangeCount === 0 || selection.isCollapsed) return '';
            return selection.toString() || '';
        } catch (_) {
            return '';
        }
    }

    function pageSelectionIsSecure() {
        try {
            const selection = window.getSelection?.();
            if (!selection || selection.rangeCount === 0 || selection.isCollapsed) return false;
            for (let index = 0; index < selection.rangeCount; index += 1) {
                const range = selection.getRangeAt(index);
                if (selectionNodeIsSecure(range.startContainer) || selectionNodeIsSecure(range.endContainer)) {
                    return true;
                }
            }
        } catch (_) {
            return false;
        }
        return false;
    }

    function selectionNodeIsSecure(node) {
        const element = node instanceof HTMLElement ? node : node?.parentElement;
        return Boolean(element?.closest?.(SENSITIVE_CONTAINER_SELECTOR));
    }

    function elementValueLength(element) {
        if (!element) return 0;
        if (isSecureElement(element)) return 0;
        if (isHtmlInput(element) || isHtmlTextArea(element)) {
            return String(element.value || '').trim().length;
        }
        if (element.isContentEditable) {
            return String(element.innerText || element.textContent || '').trim().length;
        }
        return String(element.textContent || '').trim().length;
    }

    function elementContextText(element) {
        if (!element || isSecureElement(element) || !isWritableElement(element)) return '';
        if (isHtmlInput(element) || isHtmlTextArea(element)) {
            return String(element.value || '');
        }
        if (element.isContentEditable) {
            return String(element.innerText || element.textContent || '');
        }
        return String(element.textContent || '');
    }

    function trimContextText(text) {
        const trimmed = String(text || '').trim();
        if (!trimmed) return '';
        return trimmed.slice(0, MAX_CONTEXT_TEXT_CHARS);
    }

    function elementKind(element) {
        if (!element?.tagName) return null;
        if (isHtmlInput(element)) return `input:${inputType(element) || 'text'}`;
        if (isHtmlTextArea(element)) return 'textarea';
        if (element.isContentEditable) return 'contenteditable';
        const role = element.getAttribute?.('role');
        return role ? `role:${role}` : element.tagName.toLowerCase();
    }

    function pageUrl() {
        try {
            if (location.protocol !== 'http:' && location.protocol !== 'https:') return null;
            return location.href;
        } catch (_) {
            return null;
        }
    }

    function probeContextualAssist() {
        const active = deepActiveElement();
        const secure = isSecureElement(active) || pageSelectionIsSecure();
        const isWritable = isWritableElement(active);
        const selectedInControl = secure ? '' : controlSelectionText(active);
        const selectedInPage = secure || selectedInControl ? '' : pageSelectionText();
        const selectedTextLength = (selectedInControl || selectedInPage).trim().length;
        const hasSelection = selectedTextLength > 0;
        const valueLength = elementValueLength(active);
        const selectedForContext = trimContextText(
            selectedInControl || selectedInPage);
        const draftForContext =
            !secure && !selectedForContext && isWritable
                ? trimContextText(elementContextText(active))
                : '';

        let eligible = false;
        let reason = 'none';
        let state = 'none';

        if (secure) {
            reason = 'secure_field';
            state = 'secure-field';
        } else if (hasSelection && isWritable) {
            eligible = true;
            reason = selectedInControl ? 'input_selection' : 'page_selection_in_field';
            state = 'selection-field';
        } else if (hasSelection) {
            eligible = true;
            reason = 'page_selection';
            state = 'selection';
        } else if (isWritable) {
            eligible = true;
            reason = 'focused_writable';
            state = valueLength > 0 ? 'draft' : 'empty-context';
        }

        return {
            ok: true,
            eligible,
            reason,
            state,
            isWritable,
            hasSelection,
            secure,
            valueLength,
            selectedTextLength,
            activeElement: elementKind(active),
            url: pageUrl(),
            title: document.title || null,
            frameUrl: pageUrl(),
            topFrame: window.top === window,
            timestamp: Date.now(),
            contextText: secure ? null
                : (selectedForContext || draftForContext || null)
        };
    }

    function isInPrivateRegion(node) {
        for (let current = node; current;) {
            const element = current instanceof Element ? current : current.parentElement;
            if (element?.closest(SENSITIVE_CONTAINER_SELECTOR)) return true;
            // Follow composed ancestry too. A slotted control or text node can
            // be under a private container in the shadow tree.
            current = current.assignedSlot || current.parentNode
                || (current instanceof ShadowRoot ? current.host : null);
        }
        return false;
    }

    function rangeIntersectsPrivateRegion(range) {
        const root = range.commonAncestorContainer;
        if (isInPrivateRegion(root) || isInPrivateRegion(range.startContainer)
            || isInPrivateRegion(range.endContainer)) {
            return true;
        }
        const selectedNodes = document.createTreeWalker(
            root, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_TEXT, node =>
                range.intersectsNode(node) ? NodeFilter.FILTER_ACCEPT : NodeFilter.FILTER_REJECT);
        for (let node = selectedNodes.nextNode(); node; node = selectedNodes.nextNode()) {
            if ((node instanceof Element && node.matches(SENSITIVE_CONTAINER_SELECTOR))
                || (node.assignedSlot && isInPrivateRegion(node.assignedSlot))) {
                return true;
            }
        }
        return false;
    }

    function selectionForBinding() {
        const refused = { ok: true, secure: true, contextText: '' };
        try {
            const active = deepActiveElement();
            if (isSecureElement(active) || isInPrivateRegion(active)) return refused;
            const selection = window.getSelection();
            const ranges = [];
            if (selection && !selection.isCollapsed) {
                for (let index = 0; index < selection.rangeCount; index += 1) {
                    const range = selection.getRangeAt(index);
                    if (rangeIntersectsPrivateRegion(range)) return refused;
                    ranges.push(range);
                }
            }
            // Read the same DOM ranges that were checked, including when the
            // page has shadow trees with different rendered text.
            const text = controlSelectionText(active)
                || ranges.map(range => range.toString()).join('');
            return { ok: true, secure: false, contextText: trimContextText(text) };
        } catch (_) {
            return refused;
        }
    }

    function contextualAssistContext() {
        const active = deepActiveElement();
        const secure = isSecureElement(active) || pageSelectionIsSecure();
        const isWritable = isWritableElement(active);
        if (secure) {
            return {
                ok: true,
                contextText: null,
                contextKind: 'secure-field',
                isWritable,
                hasSelection: false,
                secure,
                selectedTextLength: 0,
                valueLength: 0,
                activeElement: elementKind(active),
                url: pageUrl(),
                title: document.title || null,
                frameUrl: pageUrl(),
                topFrame: window.top === window,
                timestamp: Date.now()
            };
        }

        const selectedText = trimContextText(controlSelectionText(active) || pageSelectionText());
        if (selectedText) {
            return {
                ok: true,
                contextText: selectedText,
                contextKind: isWritable ? 'selection-field' : 'selection',
                isWritable,
                hasSelection: true,
                secure,
                selectedTextLength: selectedText.length,
                valueLength: elementValueLength(active),
                activeElement: elementKind(active),
                url: pageUrl(),
                title: document.title || null,
                frameUrl: pageUrl(),
                topFrame: window.top === window,
                timestamp: Date.now()
            };
        }

        if (!isWritable || secure) {
            return {
                ok: true,
                contextText: null,
                contextKind: secure ? 'secure-field' : 'none',
                isWritable,
                hasSelection: false,
                secure,
                selectedTextLength: 0,
                valueLength: elementValueLength(active),
                activeElement: elementKind(active),
                url: pageUrl(),
                title: document.title || null,
                frameUrl: pageUrl(),
                topFrame: window.top === window,
                timestamp: Date.now()
            };
        }

        const contextText = trimContextText(elementContextText(active));
        return {
            ok: true,
            contextText: contextText || null,
            contextKind: contextText ? 'draft' : 'empty-context',
            isWritable,
            hasSelection: false,
            secure,
            selectedTextLength: 0,
            valueLength: elementValueLength(active),
            activeElement: elementKind(active),
            url: pageUrl(),
            title: document.title || null,
            frameUrl: pageUrl(),
            topFrame: window.top === window,
            timestamp: Date.now()
        };
    }
)JS";

}  // namespace

std::u16string BuildContextualAssistScript(AssistScript which) {
  std::string_view call;
  switch (which) {
    case AssistScript::kArticleReadingTime:
      return uR"JS((() => {
      const article = document.querySelector('article');
      if (!article || !article.getClientRects().length) return {ok: false};
      const walker = document.createTreeWalker(article, NodeFilter.SHOW_TEXT);
      const skip = 'script, style, noscript, form, input, textarea, select, ' +
                   '[contenteditable], [hidden], [aria-hidden="true"]';
      let remaining = 40000;
      let words = 0;
      for (let i = 0; i < 2000; ++i) {
        const node = walker.nextNode();
        if (!node) {
          return {ok: true, minutes: words >= 120 ? Math.ceil(words / 220) : 0};
        }
        if (node.parentElement?.closest(skip)) continue;
        if (node.length > remaining) return {ok: false};
        remaining -= node.length;
        words += node.data.match(/\p{L}[\p{L}\p{M}'’-]*/gu)?.length || 0;
      }
      return {ok: false};
    })())JS";

    case AssistScript::kProbe:
      call = "return probeContextualAssist();\n";
      break;
    case AssistScript::kContext:
      call = "return contextualAssistContext();\n";
      break;
    case AssistScript::kSelection:
      call = "return selectionForBinding();\n";
      break;
    case AssistScript::kPageMetadata:
      call = R"JS(
        const canonical = document.querySelector('link[rel~="canonical"]');
        const ogUrl = document.querySelector('meta[property="og:url"]');
        return {
          ok: true,
          canonicalUrl: (canonical?.getAttribute('href') || '').slice(0, 4096),
          ogUrl: (ogUrl?.getAttribute('content') || '').slice(0, 4096)
        };
      )JS";
      break;
    case AssistScript::kPageText:
      call = R"JS(
        const MAX_PAGE_TEXT_CHARS = 40000;
        // Every node the walker returns counts, kept or skipped, so a sparse
        // tree cannot make one call walk (or style) without bound.
        const MAX_PAGE_TEXT_VISITS = 20000;
        // One text node is read at most this far before it is normalised.
        const MAX_PAGE_TEXT_NODE_CHARS = 4096;
        const SKIPPED_TAGS = new Set([
            'SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'TEXTAREA', 'INPUT',
            'SELECT', 'OPTION', 'BUTTON', 'IFRAME', 'OBJECT', 'EMBED',
            'CANVAS', 'SVG', 'MATH'
        ]);
        function skipsSubtree(element) {
            if (SKIPPED_TAGS.has(element.tagName.toUpperCase())) return true;
            if (element.hidden || element.getAttribute('aria-hidden') === 'true') return true;
            if (element.isContentEditable) return true;
            if (element.matches(SENSITIVE_CONTAINER_SELECTOR)) return true;
            const style = getComputedStyle(element);
            return style.display === 'none' || style.visibility === 'hidden';
        }
        const root = document.body;
        if (!root || skipsSubtree(root)
            || root.closest(SENSITIVE_CONTAINER_SELECTOR)) {
            return { ok: true, pageText: '' };
        }
        const pieces = [];
        let used = 0;
        let visits = 0;
        // No filter: nextSibling() and parentNode() would otherwise skip
        // rejected nodes without counting them.
        const walker = document.createTreeWalker(root, NodeFilter.SHOW_ALL);
        function advance(descend) {
            if (descend) {
                const child = walker.firstChild();
                if (child) return child;
            }
            for (;;) {
                const sibling = walker.nextSibling();
                if (sibling) return sibling;
                if (!walker.parentNode()) return null;
            }
        }
        let node = advance(true);
        while (node && used < MAX_PAGE_TEXT_CHARS
               && ++visits <= MAX_PAGE_TEXT_VISITS) {
            let descend = false;
            if (node.nodeType === Node.ELEMENT_NODE) {
                descend = !skipsSubtree(node);
            } else if (node.nodeType === Node.TEXT_NODE) {
                const head = node.substringData(
                    0, Math.min(node.length, MAX_PAGE_TEXT_NODE_CHARS));
                const text = head.replace(/\s+/g, ' ').trim();
                if (text) {
                    pieces.push(text);
                    used += text.length + 1;
                }
            }
            node = advance(descend);
        }
        return {
            ok: true,
            pageText: pieces.join(' ').slice(0, MAX_PAGE_TEXT_CHARS)
        };
      )JS";
      break;
    case AssistScript::kGlanceRouteEvidence:
      call = R"JS(
        const hasType = (value, type) => {
          const raw = value?.['@type'];
          const types = Array.isArray(raw) ? raw : [raw];
          return types.length <= 8 && types.some(value => value === type ||
            value === 'https://schema.org/' + type);
        };
        const stop = row => {
          const place = hasType(row, 'ListItem') ? row.item || row : row;
          return place && typeof place === 'object' && !Array.isArray(place) &&
            typeof place.name === 'string' && place.name.trim().length > 0;
        };
        let routeStops;
        const blocks = document.head?.querySelectorAll(
          'script[type="application/ld+json"]') || [];
        for (let i = 0; i < Math.min(blocks.length, 8); ++i) {
          const node = blocks[i].firstChild;
          if (!node || node.nodeType !== Node.TEXT_NODE || node.nextSibling ||
              node.length > 32768) continue;
          let value;
          try { value = JSON.parse(node.data); } catch { continue; }
          const objects = Array.isArray(value) ? value :
            Array.isArray(value?.['@graph']) ? value['@graph'] : [value];
          for (let j = 0; j < Math.min(objects.length, 32); ++j) {
            const route = objects[j];
            if (!hasType(route, 'TouristTrip') && !hasType(route, 'Trip')) continue;
            const itinerary = route.itinerary;
            const rows = Array.isArray(itinerary) ? itinerary :
              hasType(itinerary, 'ItemList') ? itinerary.itemListElement : null;
            if (!Array.isArray(rows) || rows.length < 2 || rows.length > 100 ||
                !rows.every(stop)) continue;
            if (routeStops !== undefined) return {ok: true};
            routeStops = rows.length;
          }
        }
        return routeStops === undefined ? {ok: true} : {ok: true, routeStops};
      )JS";
      break;
  }
  return base::UTF8ToUTF16(
      base::StrCat({"(() => {\n'use strict';\n", kHelpers, call, "})()"}));
}

}  // namespace magican::menus
