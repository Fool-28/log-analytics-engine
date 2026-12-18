#pragma once
#include <ostream>

#include "lae/engine.hpp"

namespace lae {

void print_text_report(std::ostream& os, const AnalysisResult& r);
void print_json_report(std::ostream& os, const AnalysisResult& r);

}  // namespace lae
