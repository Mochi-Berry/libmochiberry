const std = @import("std");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});

    const wasmy_mod = b.addModule("wasmyberry", .{
        .root_source_file = b.path("src/main.zig"),
        .target = target,
        .optimize = optimize,
    });

    const lib = b.addSharedLibrary(.{
        .name = "wasmyberry",
        .root_source_file = b.path("src/main.zig"),
        .target = target,
        .optimize = optimize,
    });
    lib.linkLibC();
    b.installArtifact(lib);

    // Static archive for embedders that link libwasmyberry.a directly.
    // On Windows the shared library import library is also wasmyberry.lib, so
    // the static archive gets a distinct name to avoid being overwritten.
    const static_name = if (target.result.os.tag == .windows) "wasmyberry_static" else "wasmyberry";
    const static_lib = b.addStaticLibrary(.{
        .name = static_name,
        .root_source_file = b.path("src/main.zig"),
        .target = target,
        .optimize = optimize,
    });
    static_lib.linkLibC();
    b.installArtifact(static_lib);

    const exe = b.addExecutable(.{
        .name = "wasmyberry",
        .root_source_file = b.path("src/cli.zig"),
        .target = target,
        .optimize = optimize,
    });
    exe.linkLibC();
    b.installArtifact(exe);

    const run_cmd = b.addRunArtifact(exe);
    if (b.args) |args| run_cmd.addArgs(args);
    const run_step = b.step("run", "Run wasmyberry CLI");
    run_step.dependOn(&run_cmd.step);

    // Pure-Zig test suite: `zig build test` (no wat2wasm/python needed).
    const unit_tests = b.addTest(.{
        .root_source_file = b.path("tests/tests.zig"),
        .target = target,
        .optimize = optimize,
    });
    unit_tests.linkLibC();
    unit_tests.root_module.addImport("wasmyberry", wasmy_mod);
    unit_tests.addIncludePath(b.path("include"));
    const run_unit_tests = b.addRunArtifact(unit_tests);
    const test_step = b.step("test", "Run libwasmyberry pure-Zig test suite");
    test_step.dependOn(&run_unit_tests.step);
}
