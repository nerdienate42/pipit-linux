// Keyboard layouts offered in Settings and by the installer: layout[:variant], name
#pragma once
#include <utility>

inline const std::pair<const char*, const char*> keyboardLayouts[] = {
  {"us", "English (US)"}, {"gb", "English (UK)"}, {"us:intl", "US International"}, {"us:dvorak", "Dvorak"}, {"us:colemak", "Colemak"}, {"ca", "Canadian French"},
  {"de", "German"}, {"fr", "French"}, {"es", "Spanish"}, {"latam", "Latin American"}, {"it", "Italian"}, {"pt", "Portuguese"}, {"br", "Brazilian"}, {"nl", "Dutch"},
  {"be", "Belgian"}, {"ch", "Swiss German"}, {"ch:fr", "Swiss French"}, {"se", "Swedish"}, {"no", "Norwegian"}, {"dk", "Danish"}, {"fi", "Finnish"}, {"pl", "Polish"},
  {"cz", "Czech"}, {"hu", "Hungarian"}, {"tr", "Turkish"}, {"gr", "Greek"}, {"ru", "Russian"}, {"ua", "Ukrainian"}, {"il", "Hebrew"}, {"jp", "Japanese"}};
