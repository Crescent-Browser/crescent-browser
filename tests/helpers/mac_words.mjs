// Copyright 2026 Crescent Authors. MIT License.
// A C++ source as a Mac compiles its texts: the words of computer_word.h put into their literals, so that a test can match a sentence whole.
const WORDS = {COMPUTER: 'Mac', HUB_COMPUTER: 'Hub Mac', PEER: 'Mac'};

export const macWords = source => source.replace(/("\s*)?\bCRESCENT_(COMPUTER|HUB_COMPUTER|PEER)\b(\s*")?/g,
  (all, closes, name, opens) => (closes ? '' : '"') + WORDS[name] + (opens ? '' : '"'));
