#pragma once

#ifndef SEARCH_QUERY_HPP_NEROSHOP
#define SEARCH_QUERY_HPP_NEROSHOP

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <algorithm> // std::any_of
#include <string>

namespace neroshop {

inline constexpr int NEROSHOP_MAX_SEARCH_WORDS = 32; // any further words are ignored

// Splits the search term into words that can be bound to the parameters of get_search_command()
inline QList<QByteArray> get_search_words(const QString& search_term) {
    QStringList words;
    for (QString word : search_term.simplified().split(' ')) {
        // Skip words without letters or numbers, so that "salt & pepper" does not have to match "&" (which is not in the index)
        const auto characters = word.toUcs4();
        bool has_letter_or_number = std::any_of(characters.begin(), characters.end(), [](uint character) { return QChar::isLetterOrNumber(character); });
        if (!has_letter_or_number || words.contains(word, Qt::CaseInsensitive)) continue;
        words.append(word);
        if (words.size() == NEROSHOP_MAX_SEARCH_WORDS) break;
    }
    
    QList<QByteArray> quoted_words;
    for (QString word : words) {
        // Wrap each word in double quotes for exact matching tokens with colon. Double quotes inside a word are escaped by doubling them
        quoted_words.append(QByteArray("\"") + word.replace("\"", "\"\"").toUtf8().constData() + "\""); // constData(), because SQLite stops at a null character
    }
    return quoted_words;
}

// ?1 is the first word, ?2 is the second word, and so on
// The name, tags, categories, etc. of a listing are separate rows with the same key, so each word is looked up on its own and only the keys that have all of the words are returned
inline std::string get_search_command(int word_count, int max_results) {
    std::string command = "SELECT DISTINCT key FROM mappings WHERE (search_term MATCH ?1 OR search_term MATCH ?1 || '*') AND (content = 'listing')";
    for (int i = 2; i <= word_count; i++) {
        command += " AND key IN (SELECT key FROM mappings WHERE search_term MATCH ?" + std::to_string(i) + " || '*' AND content = 'listing')";
    }
    return command + " LIMIT " + std::to_string(max_results) + ";";
}

}
#endif
