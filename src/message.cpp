#include "hl7engine/message.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace hl7 {

// A path such as OBX[3]-5[2].1.2, taken apart. 0 means the number was left out.
struct Path {
  std::string_view segment;
  std::size_t segment_index = 0;
  std::size_t field = 0;
  std::size_t repetition = 0;
  std::size_t component = 0;
  std::size_t subcomponent = 0;
};

namespace {

bool is_capital(char c) { return c >= 'A' && c <= 'Z'; }
bool is_capital_or_digit(char c) { return is_capital(c) || (c >= '0' && c <= '9'); }

// Whether `text` starts with a segment name, such as PID or PV1.
bool starts_with_name(std::string_view text) {
  return text.size() >= 3 && is_capital(text[0]) && is_capital_or_digit(text[1]) &&
         is_capital_or_digit(text[2]);
}

// `rest` is the part of the path from the mistake on.
[[noreturn]] void refuse_path(std::string_view rest) {
  throw std::invalid_argument("invalid HL7 path at \"" + std::string(rest) + "\"");
}

// The take_ functions read from the front of `rest` and remove what they read.
bool take(std::string_view& rest, char expected) {
  if (!rest.starts_with(expected)) {
    return false;
  }
  rest.remove_prefix(1);
  return true;
}

std::size_t take_number(std::string_view& rest) {
  std::size_t number = 0;
  const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), number);
  if (error != std::errc() || number == 0) {
    refuse_path(rest);
  }
  rest.remove_prefix(static_cast<std::size_t>(end - rest.data()));
  return number;
}

// "[2]" gives 2. No bracket gives 0.
std::size_t take_index(std::string_view& rest) {
  if (!take(rest, '[')) {
    return 0;
  }
  const std::size_t number = take_number(rest);
  if (!take(rest, ']')) {
    refuse_path(rest);
  }
  return number;
}

Path parse_path(std::string_view rest) {
  if (!starts_with_name(rest)) {
    refuse_path(rest);
  }
  Path path;
  path.segment = rest.substr(0, 3);
  rest.remove_prefix(3);
  path.segment_index = take_index(rest);
  if (take(rest, '-')) {
    path.field = take_number(rest);
    path.repetition = take_index(rest);
    if (take(rest, '.')) {
      path.component = take_number(rest);
      if (take(rest, '.')) {
        path.subcomponent = take_number(rest);
      }
    }
  }
  if (!rest.empty()) {
    refuse_path(rest);
  }
  return path;
}

// Part `number` of `text`, counted from 1. Without a separator, all of the text is part 1.
std::string_view part(std::string_view text, std::optional<char> separator, std::size_t number) {
  for (; number > 1; --number) {
    const std::size_t end = separator ? text.find(*separator) : std::string_view::npos;
    if (end == std::string_view::npos) {
      return {};
    }
    text.remove_prefix(end + 1);
  }
  return separator ? text.substr(0, text.find(*separator)) : text;
}

// Every part of `text`, for when all of them are needed.
std::vector<std::string_view> split(std::string_view text, std::optional<char> separator) {
  std::vector<std::string_view> parts;
  std::size_t end = 0;
  while (separator && (end = text.find(*separator)) != std::string_view::npos) {
    parts.push_back(text.substr(0, end));
    text.remove_prefix(end + 1);
  }
  parts.push_back(text);
  return parts;
}

// MSH-1 and MSH-2 hold the separators themselves, so they are never split.
bool holds_separators(const Path& path) { return path.segment == "MSH" && path.field <= 2; }

}  // namespace

std::optional<Message> Message::parse(std::string text) {
  const std::string_view all = text;
  const std::string_view header = all.substr(0, all.find_first_of("\r\n"));
  if (header.size() < 5 || !header.starts_with("MSH")) {
    return std::nullopt;
  }

  // MSH-1 is the character after "MSH". MSH-2 runs from there to the next one like it.
  const char field_separator = header[3];
  const std::string_view encoding = header.substr(4, header.find(field_separator, 4) - 4);
  if (encoding.empty()) {
    return std::nullopt;
  }

  Message message;
  message.separators_.field = field_separator;
  message.separators_.component = encoding[0];
  if (encoding.size() > 1) {
    message.separators_.repetition = encoding[1];
  }
  if (encoding.size() > 2) {
    message.separators_.escape = encoding[2];
  }
  if (encoding.size() > 3) {
    message.separators_.subcomponent = encoding[3];
  }
  message.text_ = std::move(text);  // last, because the views above point into `text`
  message.find_segments();
  return message;
}

void Message::find_segments() {
  const std::string_view all = text_;
  std::size_t line_number = 0;
  std::size_t start = 0;
  while (start < all.size()) {
    ++line_number;
    const std::size_t end = std::min(all.find_first_of("\r\n", start), all.size());
    const std::string_view line = all.substr(start, end - start);
    if (starts_with_name(line) && (line.size() == 3 || line[3] == separators_.field)) {
      segments_.push_back({start, line.size()});
    } else if (!line.empty()) {
      bad_lines_.push_back(line_number);
    }
    start = end + (all.substr(end, 2) == "\r\n" ? 2 : 1);
  }
}

// The whole field, or "" if it isn't in the message.
std::string_view Message::find_field(const Path& path) const {
  std::size_t segments_left = std::max<std::size_t>(path.segment_index, 1);
  for (const Segment& segment : segments_) {
    const std::string_view line = std::string_view(text_).substr(segment.start, segment.length);
    if (!line.starts_with(path.segment) || --segments_left > 0) {
      continue;
    }
    const std::string_view fields = line.substr(std::min<std::size_t>(4, line.size()));
    if (path.segment != "MSH") {
      return part(fields, separators_.field, path.field);
    }
    // MSH-1 is the separator after the name, so the first field behind it is MSH-2.
    return path.field == 1 ? line.substr(3, 1) : part(fields, separators_.field, path.field - 1);
  }
  return {};
}

// Numbers left out at the end mean all of it. One left out in the middle means the first.
std::string_view Message::find(const Path& path) const {
  if (path.field == 0) {
    throw std::invalid_argument("HL7 path needs a field, such as PID-5");
  }
  std::string_view text = find_field(path);
  if (holds_separators(path)) {
    const bool is_first = std::max({path.repetition, path.component, path.subcomponent}) <= 1;
    return is_first ? text : std::string_view();
  }
  if (path.repetition > 0 || path.component > 0) {
    text = part(text, separators_.repetition, std::max<std::size_t>(path.repetition, 1));
  }
  if (path.component > 0) {
    text = part(text, separators_.component, path.component);
  }
  if (path.subcomponent > 0) {
    text = part(text, separators_.subcomponent, path.subcomponent);
  }
  return text;
}

std::string Message::get(std::string_view path) const {
  Path wanted = parse_path(path);
  // find() already takes the first repetition when a component is given.
  wanted.component = std::max<std::size_t>(wanted.component, 1);
  wanted.subcomponent = std::max<std::size_t>(wanted.subcomponent, 1);
  const std::string_view text = find(wanted);
  // Cut first, decode second: a decoded separator must not split the value.
  return holds_separators(wanted) ? std::string(text) : unescape(text, separators_);
}

std::string_view Message::raw(std::string_view path) const { return find(parse_path(path)); }

std::size_t Message::count(std::string_view path) const {
  const Path wanted = parse_path(path);
  if (wanted.repetition > 0 || wanted.component > 0 ||
      (wanted.segment_index > 0 && wanted.field == 0)) {
    throw std::invalid_argument("count takes a segment or a field, such as OBX or PID-3");
  }
  if (wanted.field == 0) {
    return static_cast<std::size_t>(
        std::count_if(segments_.begin(), segments_.end(), [&](const Segment& segment) {
          return std::string_view(text_).substr(segment.start, 3) == wanted.segment;
        }));
  }
  const std::string_view text = find_field(wanted);
  if (text.empty()) {
    return 0;
  }
  if (holds_separators(wanted) || !separators_.repetition) {
    return 1;
  }
  return static_cast<std::size_t>(std::count(text.begin(), text.end(), *separators_.repetition)) +
         1;
}

std::vector<Value> Message::values() const {
  const std::string_view all = text_;
  std::map<std::string_view, std::size_t> totals;
  for (const Segment& segment : segments_) {
    ++totals[all.substr(segment.start, 3)];
  }

  std::vector<Value> found;
  std::map<std::string_view, std::size_t> seen;
  for (const Segment& segment : segments_) {
    const std::string_view line = all.substr(segment.start, segment.length);
    const std::string_view name = line.substr(0, 3);
    const std::size_t index = ++seen[name];
    std::string path(name);
    if (totals[name] > 1) {
      path += "[" + std::to_string(index) + "]";
    }

    auto fields = split(line.substr(std::min<std::size_t>(4, line.size())), separators_.field);
    if (name == "MSH") {
      fields.insert(fields.begin(), line.substr(3, 1));  // MSH-1 is the separator itself
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
      const std::string field_path = path + "-" + std::to_string(i + 1);
      if (!holds_separators({.segment = name, .field = i + 1})) {
        add_values(field_path, fields[i], found);
      } else if (!fields[i].empty()) {
        found.push_back({field_path, std::string(fields[i])});
      }
    }
  }
  return found;
}

// Adds each value in one field. A number is only shown where there is more than one to choose from.
void Message::add_values(const std::string& field_path, std::string_view field,
                         std::vector<Value>& found) const {
  const auto repetitions = split(field, separators_.repetition);
  for (std::size_t r = 0; r < repetitions.size(); ++r) {
    const auto components = split(repetitions[r], separators_.component);
    for (std::size_t c = 0; c < components.size(); ++c) {
      const auto subcomponents = split(components[c], separators_.subcomponent);
      for (std::size_t s = 0; s < subcomponents.size(); ++s) {
        if (subcomponents[s].empty()) {
          continue;
        }
        std::string path = field_path;
        if (repetitions.size() > 1) {
          path += "[" + std::to_string(r + 1) + "]";
        }
        if (components.size() > 1 || subcomponents.size() > 1) {
          path += "." + std::to_string(c + 1);
        }
        if (subcomponents.size() > 1) {
          path += "." + std::to_string(s + 1);
        }
        found.push_back({path, unescape(subcomponents[s], separators_)});
      }
    }
  }
}

const std::vector<std::size_t>& Message::bad_lines() const { return bad_lines_; }

}  // namespace hl7
