
#pragma once

#include <unordered_map>
#include <string>
#include <functional>

class SName {
private:
    // Global string table - shared across all Sname instances
    static std::unordered_map<size_t, std::string> string_table;
    
    size_t m_name_id;
    
public:
    explicit SName(const char* name) {
        constexpr std::hash<std::string> hasher;
        const std::string string_name(name);
        m_name_id = hasher(string_name);

        if (string_table.find(m_name_id) == string_table.end()) {
            string_table[m_name_id] = string_name;
        } else {

            if (string_table[m_name_id] != string_name) {

            }
        }
    }
    
    // O(1) comparison
    bool operator==(const SName& other) const {
        return m_name_id == other.m_name_id;
    }
    
    bool operator!=(const SName& other) const {
        return m_name_id != other.m_name_id;
    }
    
    // Get the actual string back from the table
    [[nodiscard]] const std::string& getString() const {
        return string_table[m_name_id];
    }
    
    [[nodiscard]] size_t getHash() const {
        return m_name_id;
    }
};

// Initialize the static member
std::unordered_map<size_t, std::string> SName::string_table;