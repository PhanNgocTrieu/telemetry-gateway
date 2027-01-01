#include "gateway/ipc/shm_segment.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>

#include <gtest/gtest.h>

namespace {

using gateway::hal::CL_Unique_Fd;
using gateway::ipc::CL_Shm_Segment;
using gateway::ipc::E_Shm_Error;
using gateway::ipc::RING_CAPACITY;
using gateway::ipc::SHM_MAGIC;
using gateway::ipc::SHM_VERSION;
using gateway::ipc::ST_Ring_Slot;
using gateway::ipc::ST_Shm_Error;
using gateway::ipc::ST_Shm_Layout;

class CL_Shm_Segment_Test : public ::testing::Test {
protected:
    void TearDown() override {
        ::shm_unlink(name().c_str());
        ::shm_unlink((name() + ".lock").c_str());
    }

    // Unique per process, so tests can run in parallel.
    static std::string name() { return "/tg_test_" + std::to_string(::getpid()); }

    static bool exists() {
        return CL_Unique_Fd{::shm_open(name().c_str(), O_RDONLY, 0)}.is_valid();
    }

    // Creates a raw file of the given size that starts with these header words.
    static void write_raw(std::size_t size, const std::array<std::uint64_t, 4>& words) {
        const CL_Unique_Fd fd{::shm_open(name().c_str(), O_RDWR | O_CREAT | O_EXCL, 0600)};
        ASSERT_TRUE(fd.is_valid());
        ASSERT_EQ(::ftruncate(fd.get(), static_cast<off_t>(size)), 0);
        if (size >= sizeof(words)) {
            ASSERT_EQ(::pwrite(fd.get(), words.data(), sizeof(words), 0),
                      static_cast<ssize_t>(sizeof(words)));
        }
    }

    static std::optional<ST_Shm_Error> open_error() {
        const auto result = CL_Shm_Segment::open(name());
        const auto* error = std::get_if<ST_Shm_Error>(&result);
        return (error != nullptr) ? std::optional<ST_Shm_Error>{*error} : std::nullopt;
    }

    static void expect_open_error(E_Shm_Error expected) {
        const auto error = open_error();
        ASSERT_TRUE(error.has_value());
        EXPECT_EQ(error->code, expected);
    }
};

// Permissions of the mapping that contains this address, for example "r--s".
std::string mapping_permissions(const void* address) {
    const auto target = reinterpret_cast<std::uintptr_t>(address);
    std::ifstream maps{"/proc/self/maps"};
    std::string line;
    while (std::getline(maps, line)) {
        std::istringstream fields{line};
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
        char dash = '\0';
        std::string permissions;
        fields >> std::hex >> begin >> dash >> end >> permissions;
        if ((target >= begin) && (target < end)) {
            return permissions;
        }
    }
    return "not mapped";
}

TEST_F(CL_Shm_Segment_Test, ReaderSeesWhatTheWriterStores) {
    auto created = CL_Shm_Segment::create(name());
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(created));
    auto opened = CL_Shm_Segment::open(name());
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(opened));
    auto& writer = std::get<CL_Shm_Segment>(created);
    auto& reader = std::get<CL_Shm_Segment>(opened);

    writer.writable_layout()->header.heartbeat_ns.store(42U);
    writer.writable_layout()->slots.back().payload.back().store(7U);

    EXPECT_NE(reader.layout(), writer.layout());
    EXPECT_EQ(reader.layout()->header.heartbeat_ns.load(), 42U);
    EXPECT_EQ(reader.layout()->slots.back().payload.back().load(), 7U);
    EXPECT_EQ(reader.layout()->header.write_index.load(), 0U);
}

TEST_F(CL_Shm_Segment_Test, ReaderMappingIsReadOnly) {
    auto created = CL_Shm_Segment::create(name());
    auto opened = CL_Shm_Segment::open(name());
    auto& writer = std::get<CL_Shm_Segment>(created);
    auto& reader = std::get<CL_Shm_Segment>(opened);
    EXPECT_EQ(reader.writable_layout(), nullptr);
    EXPECT_EQ(mapping_permissions(reader.layout()), "r--s");
    EXPECT_EQ(mapping_permissions(writer.layout()), "rw-s");
}

TEST_F(CL_Shm_Segment_Test, SecondWriterIsRefusedAndTheFirstIsUnaffected) {
    const auto first = CL_Shm_Segment::create(name());
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(first));
    const auto second = CL_Shm_Segment::create(name());
    ASSERT_TRUE(std::holds_alternative<ST_Shm_Error>(second));
    EXPECT_EQ(std::get<ST_Shm_Error>(second).code, E_Shm_Error::AlreadyRunning);
    EXPECT_FALSE(open_error().has_value());
}

TEST_F(CL_Shm_Segment_Test, WriterRemovesTheSegmentOnDestruction) {
    {
        const auto writer = CL_Shm_Segment::create(name());
        EXPECT_TRUE(exists());
    }
    EXPECT_FALSE(exists());
    expect_open_error(E_Shm_Error::NotFound);
    EXPECT_TRUE(std::holds_alternative<CL_Shm_Segment>(CL_Shm_Segment::create(name())));
}

TEST_F(CL_Shm_Segment_Test, ReaderDoesNotRemoveTheSegment) {
    const auto writer = CL_Shm_Segment::create(name());
    {
        const auto reader = CL_Shm_Segment::open(name());
        ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(reader));
    }
    EXPECT_TRUE(exists());
}

TEST_F(CL_Shm_Segment_Test, MoveKeepsOneOwner) {
    auto created = CL_Shm_Segment::create(name());
    auto& source = std::get<CL_Shm_Segment>(created);
    const auto* const layout = source.layout();
    {
        CL_Shm_Segment target{std::move(source)};
        EXPECT_EQ(source.layout(), nullptr);
        EXPECT_EQ(source.writable_layout(), nullptr);
        EXPECT_EQ(target.layout(), layout);
        source = std::move(target);
        EXPECT_EQ(source.layout(), layout);
    }
    EXPECT_TRUE(exists());
}

TEST_F(CL_Shm_Segment_Test, WriterReplacesTheSegmentOfACrashedWriter) {
    const std::string shared_name = name();
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        const auto writer = CL_Shm_Segment::create(shared_name);
        // _exit skips destructors, like a crash.
        ::_exit(std::holds_alternative<CL_Shm_Segment>(writer) ? 0 : 1);
    }
    int status = -1;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_EQ(status, 0);

    const auto old_result = CL_Shm_Segment::open(name());
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(old_result));
    const auto new_writer = CL_Shm_Segment::create(name());
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(new_writer));
    const auto new_result = CL_Shm_Segment::open(name());
    ASSERT_TRUE(std::holds_alternative<CL_Shm_Segment>(new_result));

    // The old mapping stays readable, and the generation shows it was replaced.
    const auto& old_header = std::get<CL_Shm_Segment>(old_result).layout()->header;
    const auto& new_header = std::get<CL_Shm_Segment>(new_result).layout()->header;
    EXPECT_EQ(old_header.magic.load(), SHM_MAGIC);
    EXPECT_NE(old_header.generation.load(), new_header.generation.load());
}

TEST_F(CL_Shm_Segment_Test, EmptyFileIsNotReady) {
    write_raw(0U, {});
    expect_open_error(E_Shm_Error::NotReady);
}

TEST_F(CL_Shm_Segment_Test, ZeroMagicIsNotReady) {
    write_raw(sizeof(ST_Shm_Layout), {0U, SHM_VERSION, sizeof(ST_Ring_Slot), RING_CAPACITY});
    expect_open_error(E_Shm_Error::NotReady);
}

TEST_F(CL_Shm_Segment_Test, WrongMagicIsRejected) {
    write_raw(sizeof(ST_Shm_Layout), {1U, SHM_VERSION, sizeof(ST_Ring_Slot), RING_CAPACITY});
    expect_open_error(E_Shm_Error::BadMagic);
}

TEST_F(CL_Shm_Segment_Test, OtherVersionIsReportedEvenIfTheSizeDiffers) {
    write_raw(4096U, {SHM_MAGIC, SHM_VERSION + 1U, 32U, 64U});
    expect_open_error(E_Shm_Error::VersionMismatch);
    EXPECT_EQ(open_error()->found_version, SHM_VERSION + 1U);
}

TEST_F(CL_Shm_Segment_Test, TruncatedFilesAreRejectedWithoutSigbus) {
    write_raw(8U, {});
    expect_open_error(E_Shm_Error::SizeMismatch);
    ASSERT_EQ(::shm_unlink(name().c_str()), 0);
    write_raw(4096U, {SHM_MAGIC, SHM_VERSION, sizeof(ST_Ring_Slot), RING_CAPACITY});
    expect_open_error(E_Shm_Error::SizeMismatch);
}

TEST_F(CL_Shm_Segment_Test, OtherCapacityIsRejected) {
    write_raw(sizeof(ST_Shm_Layout),
              {SHM_MAGIC, SHM_VERSION, sizeof(ST_Ring_Slot), RING_CAPACITY / 2U});
    expect_open_error(E_Shm_Error::SizeMismatch);
}

TEST_F(CL_Shm_Segment_Test, InvalidNameReportsTheSystemError) {
    const auto result = CL_Shm_Segment::create("/a/b");
    ASSERT_TRUE(std::holds_alternative<ST_Shm_Error>(result));
    EXPECT_EQ(std::get<ST_Shm_Error>(result).code, E_Shm_Error::SystemError);
    EXPECT_NE(std::get<ST_Shm_Error>(result).system_error, 0);
}

}  // namespace
