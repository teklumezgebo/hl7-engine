#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hl7 {

struct Path;  // a path taken apart, see message.cpp

// One value and the path that reads it, e.g. {"PID-5.1", "DOE"}.
struct Value {
  std::string path;
  std::string text;

  bool operator==(const Value&) const = default;
};

// A parsed HL7 v2 message. Values are looked up by path: OBX[3]-5[2].1.2 is segment, field,
// repetition, component and subcomponent, all counted from 1 (design doc M1 6.4).
// A path that isn't valid throws std::invalid_argument.
class Message {
 public:
  // Returns nullopt if the text doesn't start with a usable MSH line.
  [[nodiscard]] static std::optional<Message> parse(std::string text);

  // One value. Numbers left out mean the first. "" if it isn't in the message.
  [[nodiscard]] std::string get(std::string_view path) const;

  // The text as sent. Numbers left out at the end mean all of it. "" if it isn't in the message.
  // The view is only valid while this Message exists.
  [[nodiscard]] std::string_view raw(std::string_view path) const;

  // How many segments ("OBX") or repetitions of a field ("PID-3"). An empty field has 0.
  [[nodiscard]] std::size_t count(std::string_view path) const;

  // Every value that isn't empty, in message order.
  [[nodiscard]] std::vector<Value> values() const;

  // Numbers of the lines that aren't segments, counted from 1. Never their text: it may be
  // patient data.
  [[nodiscard]] const std::vector<std::size_t>& bad_lines() const;

 private:
  // Where a segment is in text_. A position stays right when the Message is copied or moved; a
  // view into text_ might not.
  struct Segment {
    std::size_t start;
    std::size_t length;
  };

  Message() = default;  // only parse() makes one
  void find_segments();
  std::string_view find_field(const Path& path) const;
  std::string_view find(const Path& path) const;
  void add_values(const std::string& field_path, std::string_view field,
                  std::vector<Value>& found) const;

  std::string text_;
  std::vector<Segment> segments_;
  std::vector<std::size_t> bad_lines_;
  char field_separator_ = '|';
  // Empty if the message doesn't declare one. Then nothing is split on it.
  std::optional<char> component_separator_;
  std::optional<char> repetition_separator_;
  std::optional<char> subcomponent_separator_;
};

}  // namespace hl7
