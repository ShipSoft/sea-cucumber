// SPDX-FileCopyrightText: CERN for the benefit of the SHiP Collaboration
// SPDX-License-Identifier: LGPL-3.0-or-later
//
// Dependency-free, like eslint.config.js: conda-forge ships no shareable
// stylelint config, so the rules are spelled out. They catch mistakes
// (unknown or invalid names, duplicates that override each other) and leave
// formatting to prettier.

export default {
  rules: {
    "annotation-no-unknown": true,
    "at-rule-no-unknown": true,
    "block-no-empty": true,
    "color-no-invalid-hex": true,
    "custom-property-no-missing-var-function": true,
    "declaration-block-no-duplicate-properties": [
      true,
      { ignore: ["consecutive-duplicates-with-different-syntaxes"] },
    ],
    "declaration-block-no-shorthand-property-overrides": true,
    "function-no-unknown": true,
    "media-feature-name-no-unknown": true,
    // Both off for the same reason: the "font categories" and "grow
    // containers" sections at the end of web/css/app.css restate selectors
    // from earlier (.btn, .fpanel__title, .fpanel__bar, ...) to override one
    // property each, by cascade order. no-duplicate-selectors flags the
    // repeats, and no-descending-specificity flags them coming after more
    // specific variants such as .btn:hover. Neither rule looks at which
    // properties the rules set, and these set different ones.
    "no-descending-specificity": null,
    "no-duplicate-selectors": null,
    "no-invalid-double-slash-comments": true,
    "no-invalid-position-at-import-rule": true,
    "property-no-unknown": true,
    "selector-pseudo-class-no-unknown": true,
    "selector-pseudo-element-no-unknown": true,
    "selector-type-no-unknown": true,
    "string-no-newline": true,
    "unit-no-unknown": true,
  },
};
