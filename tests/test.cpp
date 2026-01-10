#include <iostream>
#include <fstream>
#include <string>

int main() {
    // 1. Create and open a file for both input and output
    // ios::in | ios::out mode is needed for read/write with fstream
    std::fstream myFile("project.prime", std::ios::in | std::ios::out);

    // Check if the file opened successfully
    if (!myFile.is_open()) {
        std::cerr << "Error opening file!" << std::endl;
        return 1;
    }

    myFile.seekp(0, std::ios::beg); // sets the *output* position indicator
    myFile.seekg(0, std::ios::beg);
    std::string line;
    while (std::getline(myFile, line)) {
        std::cout << line << std::endl;
    }

    // 2. Writing to the file (output position starts at the beginning)

    // Reposition to the beginning to read what was just written
    myFile.seekp(0, std::ios::beg); // sets the *output* position indicator
    myFile.seekg(0, std::ios::beg); // sets the *input* position indicator

    // 3. Reading from the file

    std::cout << "Reading from the file" << std::endl;
    // Use a while loop with getline to read the file line by line
    while (std::getline(myFile, line)) {
        std::cout << line << std::endl;
    }

    // 4. Close the file
    myFile.close();

    return 0;
}
