#include "DataSource.hpp"

// A DataSource has no behaviour of its own - it holds values and nothing else.
// That is the point: everything interesting about it is done to it from outside,
// by binding.

DataSource::DataSource() {
    SetName("DataSource");
}

DataSource::~DataSource() {
    TriggerCall("Deleted");
}
