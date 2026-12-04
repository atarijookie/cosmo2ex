#ifndef TRANSLITERATE_H
#define TRANSLITERATE_H

#include <string>

// Replace UTF-8 chars with diacritics (and Greek / Cyrillic letters) with ASCII equivalents, e.g. 'Červený' -> 'Cerveny'.
// Valid UTF-8 chars without equivalent become single '_', bytes which are not valid UTF-8 are copied unchanged.
// Combining marks (U+0300 - U+036F, e.g. macOS decomposed names) are dropped.
void transliterateToAscii(const std::string& in, std::string& out);

// Atari (ST charset) name -> host UTF-8 name, which can be stored on Linux, macOS and Windows / FAT: chars 0x80 - 0xb8
// to their Unicode equivalent, other high chars to U+F700 + char, '?' (only when convertQuestionMark) to U+FF1F.
void atariNameToHost(const std::string& in, std::string& out, bool convertQuestionMark);

// The reverse of atariNameToHost() - only for names, which could have been created by TOS: false if the name contains
// a char which has no Atari equivalent, lower case a-z, space, '*' or a plain '?' (then it gets the usual shortening).
bool hostNameToAtari(const std::string& in, std::string& out);

#endif // TRANSLITERATE_H
