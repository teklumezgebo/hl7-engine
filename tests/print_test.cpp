// Tests for hl7-print (issue #19, M1 task 6). Design doc M1: section 6.7.
// Each test starts the real program on a file and reads what it prints.
// To work through them one at a time while implementing:
//   ctest --preset dev -R PrintTest.PrintsEveryValueOfTheSample

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

struct Result {
  int exit_code = -1;
  std::string out;
  std::string err;
};

class PrintTest : public testing::Test {
 protected:
  void SetUp() override {
    std::string name = (std::filesystem::temp_directory_path() / "hl7print.XXXXXX").string();
    ASSERT_NE(::mkdtemp(name.data()), nullptr);
    dir_ = name;
  }
  void TearDown() override { std::filesystem::remove_all(dir_); }

  Result run(const std::vector<std::string>& args) {
    std::string command = "'" HL7_PRINT_PATH "'";
    for (const std::string& arg : args) {
      command += " '" + arg + "'";
    }
    command += " >'" + (dir_ / "out").string() + "' 2>'" + (dir_ / "err").string() + "'";
    const int status = std::system(command.c_str());
    return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, read(dir_ / "out"), read(dir_ / "err")};
  }

  Result print(const std::string& text) {
    const std::filesystem::path file = dir_ / "message.hl7";
    std::ofstream(file, std::ios::binary) << text;
    return run({file.string()});
  }

  std::filesystem::path dir_;

 private:
  static std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }
};

}  // namespace

// ---------- what it prints ----------

// The M0 design doc 5.2 sample.
TEST_F(PrintTest, PrintsEveryValueOfTheSample) {
  const Result result = print(
      "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1\r"
      "EVN|A01|20261220103000\r"
      "PID|1||123456^^^HOSP^MR||DOE^JANE^A||19800115|F\r"
      "PV1|1|I|4WEST^401^A\r");
  EXPECT_EQ(result.exit_code, 0);
  EXPECT_EQ(result.err, "");
  EXPECT_EQ(result.out,
            "MSH-1       |\n"
            "MSH-2       ^~\\&\n"
            "MSH-3       REGSYS\n"
            "MSH-4       HOSP\n"
            "MSH-5       EHR\n"
            "MSH-6       HOSP\n"
            "MSH-7       20261220103000\n"
            "MSH-9.1     ADT\n"
            "MSH-9.2     A01\n"
            "MSH-9.3     ADT_A01\n"
            "MSH-10      MSG00001\n"
            "MSH-11      P\n"
            "MSH-12      2.5.1\n"
            "EVN-1       A01\n"
            "EVN-2       20261220103000\n"
            "PID-1       1\n"
            "PID-3.1     123456\n"
            "PID-3.4     HOSP\n"
            "PID-3.5     MR\n"
            "PID-5.1     DOE\n"
            "PID-5.2     JANE\n"
            "PID-5.3     A\n"
            "PID-7       19800115\n"
            "PID-8       F\n"
            "PV1-1       1\n"
            "PV1-2       I\n"
            "PV1-3.1     4WEST\n"
            "PV1-3.2     401\n"
            "PV1-3.3     A\n");
}

// Paths can be longer than the column. The value must not stick to them.
TEST_F(PrintTest, LongPathsKeepASpaceBeforeTheValue) {
  const Result result = print("MSH|^~\\&\rOBX|1\rOBX|||||||||abc^d\rOBX|||||||||a~b^c&d\r");
  EXPECT_NE(result.out.find("\nOBX[2]-9.1  abc\n"), std::string::npos) << result.out;
  EXPECT_NE(result.out.find("\nOBX[2]-9.2  d\n"), std::string::npos) << result.out;
  EXPECT_NE(result.out.find("\nOBX[3]-9[1] a\n"), std::string::npos) << result.out;
  EXPECT_NE(result.out.find("\nOBX[3]-9[2].2.2 d\n"), std::string::npos) << result.out;
}

TEST_F(PrintTest, ShowsDecodedTextAndLeavesOtherLettersAlone) {
  const Result result = print("MSH|^~\\&\rNK1|Smith \\T\\ Sons|M\xC3\xBCller\r");
  EXPECT_NE(result.out.find("\nNK1-1       Smith & Sons\n"), std::string::npos) << result.out;
  EXPECT_NE(result.out.find("\nNK1-2       M\xC3\xBCller\n"), std::string::npos) << result.out;
}

// Each value stays on one line, and can't send commands to the terminal (ESC, 1B).
TEST_F(PrintTest, ShowsControlCharactersAsCodes) {
  const Result result = print("MSH|^~\\&\rNTE|a\\X0D0A\\PID-5.1     FAKE|a\tb|\x1B[31mred|\x7F|" +
                              std::string(1, '\0') + "|\x1F \r");
  EXPECT_EQ(result.exit_code, 0);
  EXPECT_EQ(result.out,
            "MSH-1       |\n"
            "MSH-2       ^~\\&\n"
            "NTE-1       a\\X0D\\\\X0A\\PID-5.1     FAKE\n"
            "NTE-2       a\\X09\\b\n"
            "NTE-3       \\X1B\\[31mred\n"
            "NTE-4       \\X7F\\\n"
            "NTE-5       \\X00\\\n"
            "NTE-6       \\X1F\\ \n");
}

// ---------- bad lines ----------

// Only the number, as everywhere else: never what the line says.
TEST_F(PrintTest, BadLineNumbersGoToStderr) {
  const Result result = print("MSH|^~\\&\rcall Ana Silva\rPID|1\r\rback at 5\r");
  EXPECT_EQ(result.exit_code, 0);
  EXPECT_EQ(result.out,
            "MSH-1       |\n"
            "MSH-2       ^~\\&\n"
            "PID-1       1\n");
  EXPECT_EQ(result.err, "line 2 is not a segment\nline 5 is not a segment\n");
}

// ---------- when it can't work ----------

TEST_F(PrintTest, WrongNumberOfArgumentsShowsTheUsage) {
  for (const std::vector<std::string>& args : {std::vector<std::string>{}, {"a.hl7", "b.hl7"}}) {
    SCOPED_TRACE(args.size());
    const Result result = run(args);
    EXPECT_EQ(result.exit_code, 2);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "usage: hl7-print FILE\n");
  }
}

TEST_F(PrintTest, FileThatCannotBeReadIsAnError) {
  for (const std::string& path : {(dir_ / "missing.hl7").string(), dir_.string()}) {
    SCOPED_TRACE(path);
    const Result result = run({path});
    EXPECT_EQ(result.exit_code, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "hl7-print: can't read " + path + "\n");
  }
}

TEST_F(PrintTest, FileThatIsNotAMessageIsAnError) {
  for (const std::string text : {"", "PID|1||1001||Silva^Ana\r", "MSH|"}) {
    SCOPED_TRACE(text);
    const Result result = print(text);
    EXPECT_EQ(result.exit_code, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "hl7-print: " + (dir_ / "message.hl7").string() +
                              " is not an HL7 message: it needs a usable MSH line first\n");
  }
}
