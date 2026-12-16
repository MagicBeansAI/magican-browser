// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/ambient_script.h"

namespace magican::signals {

namespace {

// Adapted from magicutor/extension/ambient_browsing.js:16-157 (meetable_bot
// a61d33085). Metadata skips HTML serialization. The chrome.runtime.sendMessage of :127-131 became
// magican.ambientSignal(signal), the page-signals world's binding. The
// history wrappers stay: they wrap this world's `history`, so page-initiated
// pushState never reaches them and page_change fires on popstate only, as
// it did in the extension's isolated world.
constexpr std::string_view kAmbientScript = R"JS(
(function () {
    if (window.top !== window) {
        return; // top frame only — skip iframes
    }

    const SENSITIVE_PARAM = /token|secret|password|passwd|auth|key|session|csrf|xsrf|otp/i;
    const DEBOUNCE_MS = 1200;

    function safeUrl(rawUrl) {
        if (!rawUrl || typeof rawUrl !== 'string') return { url: null, origin: null };
        try {
            const parsed = new URL(rawUrl);
            if (parsed.protocol !== 'http:' && parsed.protocol !== 'https:') {
                return { url: null, origin: null };
            }
            for (const key of [...parsed.searchParams.keys()]) {
                if (SENSITIVE_PARAM.test(key)) parsed.searchParams.set(key, '[REDACTED]');
            }
            parsed.hash = '';
            return { url: parsed.toString(), origin: parsed.origin };
        } catch (_) {
            return { url: null, origin: null };
        }
    }

    function collectDomMetadata() {
        const summary = {
            formCount: 0,
            inputCount: 0,
            buttonCount: 0,
            linkCount: 0,
            headingCount: 0,
            iframeCount: 0,
            passwordInputCount: 0
        };
        const headings = [];
        try {
            // One document traversal supplies all structural counts and the
            // same first five non-empty h1/h2 labels as the previous query.
            for (const element of document.querySelectorAll(
                'form,input,textarea,select,button,a,h1,h2,h3,h4,h5,h6,iframe'
            )) {
                const tag = element.localName;
                if (tag === 'form') summary.formCount++;
                if (tag === 'input' || tag === 'textarea' || tag === 'select') {
                    summary.inputCount++;
                }
                if (tag === 'input' && element.matches('input[type="password"]')) {
                    summary.passwordInputCount++;
                }
                if (tag === 'button') summary.buttonCount++;
                if (tag === 'a') summary.linkCount++;
                if (tag === 'iframe') summary.iframeCount++;
                if (/^h[1-6]$/.test(tag)) summary.headingCount++;
                if ((tag === 'h1' || tag === 'h2') && headings.length < 5) {
                    const text = (element.textContent || '').trim();
                    if (text.length > 0) {
                        headings.push(text.length > 120 ? `${text.slice(0, 120)}…` : text);
                    }
                }
            }
        } catch (_) {
            // Never report an incomplete password scan as a safe page.
            return null;
        }
        return { summary, headings };
    }

    function newId() {
        if (globalThis.crypto?.randomUUID) return globalThis.crypto.randomUUID();
        return `amb_${Date.now()}_${Math.random().toString(16).slice(2)}`;
    }

    function capture(eventKind) {
        const { url, origin } = safeUrl(location.href);
        if (!origin) return; // non-http / unparseable → skip

        const metadata = collectDomMetadata();
        if (!metadata) return;
        const { summary, headings } = metadata;
        const title = (document.title || '').trim();
        const headingCount = summary.headingCount || 0;
        const hasPasswordField = summary.passwordInputCount > 0;
        // Avoid serializing the full DOM just to estimate its size. Unknown is
        // safer than reporting zero as if it were a measured byte count.
        const domEstimatedBytes = null;
        const signal = {
            signal_id: newId(),
            origin,
            surface: 'browser',
            event_kind: eventKind,
            summary: title.length > 200 ? `${title.slice(0, 200)}…` : title,
            safe_url: url,
            path: location.pathname,
            title,
            content_type: document.contentType || 'text/html',
            dom_estimated_bytes: domEstimatedBytes,
            heading_count: headingCount,
            has_password_field: hasPasswordField,
            // Metadata-first only: sanitized url, title, a few headings, structure.
            // No body text / HTML. The server further redacts secret-keyed fields.
            extracted_fields: {
                url,
                path: location.pathname,
                title,
                content_type: document.contentType || 'text/html',
                dom_estimated_bytes: domEstimatedBytes,
                heading_count: headingCount,
                has_password_field: hasPasswordField,
                headings,
                dom_summary: summary
            },
            dedupe_key: `browser:${origin}:${location.pathname}`,
            // A page with password inputs is sensitive; flag it so the server can
            // down-rank / suppress (capture stays metadata-only regardless).
            sensitivity: hasPasswordField ? 'sensitive' : 'unknown'
        };

        try {
            magican.ambientSignal(signal);
        } catch (_) {
            // Background may be asleep/unavailable; best-effort, dropped silently.
        }
    }

    let timer = null;
    function schedule(eventKind) {
        clearTimeout(timer);
        timer = setTimeout(() => capture(eventKind), DEBOUNCE_MS);
    }

    // Initial load.
    schedule('page_load');

    // SPA route changes: wrap history + popstate so single-page navigations
    // (which don't reload the content script) still emit a signal.
    const fireRouteChange = () => schedule('page_change');
    for (const method of ['pushState', 'replaceState']) {
        const original = history[method];
        if (typeof original === 'function') {
            history[method] = function () {
                const result = original.apply(this, arguments);
                fireRouteChange();
                return result;
            };
        }
    }
    window.addEventListener('popstate', fireRouteChange);
})();
)JS";

}  // namespace

std::string_view AmbientScript() {
  return kAmbientScript;
}

}  // namespace magican::signals
