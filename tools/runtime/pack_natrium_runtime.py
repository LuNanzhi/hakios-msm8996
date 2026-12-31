"""Package a CI-built natrium image and a local runtime without rebuilding code."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from verify_natrium_image import BASE, align, image_contents, unpack

PAYLOAD_BASE = 0x40000
ABOOT_DTB = 0x82800000


def mach_header(data):
    magic, cpu, subtype, kind = unpack("4I", data)
    if magic != 0xFEEDFACF or cpu != 0x0100000C or (subtype & 0xFFFFFF) not in (0, 1):
        raise ValueError("Expected a thin, generic ARM64 Mach-O")
    return kind


def runtime_folders(runtime):
    if runtime:
        for directory in ("usr/lib", "System"):
            source = runtime / directory
            if source.is_dir():
                yield directory, source


def build_root(base, dyld, probe, runtime, tools, work, cryptex=False):
    icu_source = os.environ.get("NATRIUM_ICU_DATA")
    sys.path.insert(0, str(tools))
    from apfs import Container, RawImage, pick_volume

    if not hasattr(os, "pread"):
        def read_at(self, offset, length):
            import msvcrt
            msvcrt.setmode(self.fd, os.O_BINARY)
            os.lseek(self.fd, offset, os.SEEK_SET)
            return os.read(self.fd, length)
        RawImage.read = read_at

    if mach_header(dyld.read_bytes()) != 7 or mach_header(probe.read_bytes()) != 2:
        raise ValueError("Expected a dyld and a probe executable")
    source = work / "open-root.apfs"
    source.write_bytes(base)
    container = Container(str(source))
    root = work / "root"
    for directory in ("dev", "etc", "tmp", "mnt", "sbin", "bin", "usr/lib"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    if cryptex:
        (root / "System/Cryptexes/OS").mkdir(parents=True)
        (root / "private/preboot").mkdir(parents=True)
    try:
        volume = pick_volume(container, "Root")
        init = volume.inode(volume.lookup("/sbin/launchd")[0]).contents()
        if b"/etc/natrium-runtime-smoke\0" not in init:
            raise ValueError("The GitHub-built PID 1 has no runtime test")
        if os.environ.get("NATRIUM_VERIFY_FRESH_LOGS") == "1":
            for directory in ("diagnostics", "diagnostics/timesync", "uuidtext"):
                if f"/private/var/db/{directory}/.migrated\0".encode() not in init:
                    raise ValueError(f"Missing log directory initialization for {directory}")
        (root / "sbin/launchd").write_bytes(init)
    finally:
        container.close()

    for directory, source in runtime_folders(runtime):
        shutil.copytree(source, root / directory, dirs_exist_ok=True)
    shutil.copyfile(dyld, root / "usr/lib/dyld")
    shutil.copyfile(probe, root / "bin/natrium-libsystem-probe")
    (root / "etc/natrium-runtime-smoke").touch()
    modes = work / "modes"
    manifest = (
        "100755\t0\t0\tsbin/launchd\n"
        "100755\t0\t0\tusr/lib/dyld\n"
        "100755\t0\t0\tbin/natrium-libsystem-probe\n"
    )
    if cryptex:
        # XNU resolves this path to identify the volume that owns the shared cache.
        manifest += "120777\t0\t0\tprivate/preboot/Cryptexes\t/System/Cryptexes/OS\n"
    bootstrap = os.environ.get("NATRIUM_BOOTSTRAP_DIR")
    if bootstrap:
        bootstrap = Path(bootstrap)
        for source, target in (("sbin/launchd", "sbin/apple-launchd"),
                               ("usr/libexec/xpcproxy", "usr/libexec/xpcproxy")):
            binary = bootstrap / source
            if mach_header(binary.read_bytes()) != 2:
                raise ValueError(f"Expected an ARM64 executable at {binary}")
            destination = root / target
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(binary, destination)
            manifest += f"100755\t0\t0\t{target}\n"
        for target in ("sbin/fsck", "sbin/mount", "usr/libexec/cc_fips_test",
                       "usr/libexec/dirs_cleaner", "usr/libexec/launchd_cache_loader",
                       "usr/sbin/notifyd",
                       "System/Library/Filesystems/apfs.fs/fsck_apfs",
                       "System/Library/Filesystems/apfs.fs/mount_apfs"):
            binary = bootstrap / target
            if mach_header(binary.read_bytes()) != 2:
                raise ValueError(f"Expected an ARM64 executable at {binary}")
            destination = root / target
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(binary, destination)
            manifest += f"100755\t0\t0\t{target}\n"
        version = bootstrap / "System/Library/CoreServices/SystemVersion.plist"
        if not version.is_file():
            raise ValueError(f"Missing original SystemVersion.plist at {version}")
        destination = root / "System/Library/CoreServices/SystemVersion.plist"
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(version, destination)
        cache = bootstrap / "System/Library/xpc/launchd-notifyd.plist"
        if not cache.is_file():
            raise ValueError(f"Missing launchd job cache at {cache}")
        cache_target = root / "System/Library/xpc/launchd.plist"
        cache_target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(cache, cache_target)
        notify_job = bootstrap / "System/Library/LaunchDaemons/com.apple.notifyd.plist"
        if not notify_job.is_file():
            raise ValueError(f"Missing notifyd launch job at {notify_job}")
        job_target = root / "System/Library/LaunchDaemons/com.apple.notifyd.plist"
        job_target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(notify_job, job_target)
        native_logd = os.environ.get("NATRIUM_NATIVE_LOGD_DIR")
        if native_logd:
            source = Path(native_logd)
            original_cache = plistlib.loads((bootstrap / "System/Library/xpc/launchd.plist").read_bytes())
            test_cache = plistlib.loads(cache_target.read_bytes())
            notify_path = "/System/Library/LaunchDaemons/com.apple.notifyd.plist"
            diagnostic_notify = dict(test_cache["LaunchDaemons"][notify_path])
            diagnostic_notify["ProgramArguments"] = ["/usr/sbin/notifyd", "-d", "-log_file", "/dev/console"]
            test_cache["LaunchDaemons"][notify_path] = diagnostic_notify
            job_target.write_bytes(plistlib.dumps(diagnostic_notify, fmt=plistlib.FMT_BINARY))
            for name in ("logd", "logd_helper"):
                program = f"usr/libexec/{name}"
                binary = source / program
                if mach_header(binary.read_bytes()) != 2:
                    raise ValueError(f"Expected the original ARM64 executable at {binary}")
                shutil.copyfile(binary, root / program)
                manifest += f"100755\t0\t0\t{program}\n"
                job_path = f"/System/Library/LaunchDaemons/com.apple.{name}.plist"
                if name == "logd_helper" and os.environ.get("NATRIUM_NO_LOGD_HELPER_JOB") == "1":
                    # Diagnostic only: keep the binary, omit the job from this RAM boot.
                    test_cache["LaunchDaemons"].pop(job_path, None)
                    if (root / job_path.lstrip("/")).exists():
                        raise ValueError("Unexpected standalone logd_helper job")
                    continue
                job = dict(original_cache["LaunchDaemons"][job_path])
                if name == "logd":
                    job.pop("_LimitLoadToVariant", None)
                    job.pop("LimitLoadFromHardware", None)
                    job["KeepAlive"] = False
                elif os.environ.get("NATRIUM_STOCK_LOGD_HELPER") != "1":
                    job["RunAtLoad"] = True
                test_cache["LaunchDaemons"][job_path] = job
                (root / job_path.lstrip("/")).write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
            prefsd_program = "usr/sbin/cfprefsd"
            prefsd_binary = source / prefsd_program
            if mach_header(prefsd_binary.read_bytes()) != 2:
                raise ValueError(f"Expected the original ARM64 executable at {prefsd_binary}")
            prefsd_destination = root / prefsd_program
            prefsd_destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(prefsd_binary, prefsd_destination)
            manifest += f"100755\t0\t0\t{prefsd_program}\n"
            prefsd_job_path = "/System/Library/LaunchDaemons/com.apple.cfprefsd.xpc.daemon.plist"
            prefsd_job = dict(original_cache["LaunchDaemons"][prefsd_job_path])
            prefsd_job["RunAtLoad"] = True
            prefsd_job["KeepAlive"] = False
            test_cache["LaunchDaemons"][prefsd_job_path] = prefsd_job
            (root / prefsd_job_path.lstrip("/")).write_bytes(plistlib.dumps(prefsd_job, fmt=plistlib.FMT_BINARY))
            prefsd_system_path = "/System/Library/LaunchDaemons/com.apple.cfprefsd.xpc.daemon.system.plist"
            prefsd_system_job = dict(original_cache["LaunchDaemons"][prefsd_system_path])
            prefsd_system_job.pop("Disabled", None)
            prefsd_system_job["RunAtLoad"] = True
            prefsd_system_job["KeepAlive"] = False
            test_cache["LaunchDaemons"][prefsd_system_path] = prefsd_system_job
            (root / prefsd_system_path.lstrip("/")).write_bytes(plistlib.dumps(prefsd_system_job, fmt=plistlib.FMT_BINARY))
            distnoted_program = "usr/sbin/distnoted"
            distnoted_binary = source / distnoted_program
            if mach_header(distnoted_binary.read_bytes()) != 2:
                raise ValueError(f"Expected the original ARM64 executable at {distnoted_binary}")
            distnoted_destination = root / distnoted_program
            distnoted_destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(distnoted_binary, distnoted_destination)
            manifest += f"100755\t0\t0\t{distnoted_program}\n"
            distnoted_job_path = "/System/Library/LaunchDaemons/com.apple.distnoted.xpc.daemon.plist"
            distnoted_job = dict(original_cache["LaunchDaemons"][distnoted_job_path])
            distnoted_job.pop("LimitLoadToSessionType", None)
            distnoted_job["RunAtLoad"] = True
            distnoted_job["KeepAlive"] = False
            test_cache["LaunchDaemons"][distnoted_job_path] = distnoted_job
            (root / distnoted_job_path.lstrip("/")).write_bytes(plistlib.dumps(distnoted_job, fmt=plistlib.FMT_BINARY))
            timed_program = "usr/libexec/timed"
            timed_binary = source / timed_program
            if mach_header(timed_binary.read_bytes()) != 2:
                raise ValueError(f"Expected the original ARM64 executable at {timed_binary}")
            timed_destination = root / timed_program
            timed_destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(timed_binary, timed_destination)
            manifest += f"100755\t0\t0\t{timed_program}\n"
            timed_job_path = "/System/Library/LaunchDaemons/com.apple.timed.plist"
            timed_job = dict(original_cache["LaunchDaemons"][timed_job_path])
            for key in ("_LimitLoadFromBootMode", "LaunchEvents", "StartInterval", "JetsamProperties"):
                timed_job.pop(key, None)
            timed_job["RunAtLoad"] = True
            timed_job["KeepAlive"] = False
            test_cache["LaunchDaemons"][timed_job_path] = timed_job
            (root / timed_job_path.lstrip("/")).write_bytes(plistlib.dumps(timed_job, fmt=plistlib.FMT_BINARY))
            analytics_program = "System/Library/PrivateFrameworks/CoreAnalytics.framework/Support/analyticsd"
            analytics_binary = source / analytics_program
            if mach_header(analytics_binary.read_bytes()) != 2:
                raise ValueError(f"Expected the original ARM64 executable at {analytics_binary}")
            analytics_destination = root / analytics_program
            analytics_destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(analytics_binary, analytics_destination)
            manifest += f"100755\t0\t0\t{analytics_program}\n"
            for framework, names in (
                    # The 18 MB defaultConfig.json would exceed aboot's fixed
                    # DTB boundary; keep this an isolated bundle-path test.
                    ("CoreAnalytics", ("Info.plist", "marketMap.sqlite")),
                    ("OSAnalytics", ("Info.plist", "defaultTasking.plist", "submissionConfig.plist")),
                    ("OSASubmissionClient", ("Info.plist",))):
                for name in names:
                    relative = f"System/Library/PrivateFrameworks/{framework}.framework/{name}"
                    original = source / relative
                    if not original.is_file() or not original.stat().st_size:
                        raise ValueError(f"Missing original analytics resource: {original}")
                    target = root / relative
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(original, target)
                    manifest += f"100644\t0\t0\t{relative}\n"
            analytics_job_path = "/System/Library/LaunchDaemons/com.apple.analyticsd.plist"
            analytics_job = dict(original_cache["LaunchDaemons"][analytics_job_path])
            analytics_job.pop("LaunchEvents", None)
            analytics_job["RunAtLoad"] = True
            analytics_job["KeepAlive"] = False
            test_cache["LaunchDaemons"][analytics_job_path] = analytics_job
            (root / analytics_job_path.lstrip("/")).write_bytes(plistlib.dumps(analytics_job, fmt=plistlib.FMT_BINARY))
            for mdns_program, mdns_key, mdns_run in (
                    ("usr/sbin/mDNSResponder", "/System/Library/LaunchDaemons/com.apple.mDNSResponder.plist", True),
                    ("usr/sbin/mDNSResponderHelper", "/System/Library/LaunchDaemons/com.apple.mDNSResponderHelper.plist", True)):
                mdns_binary = source / mdns_program
                if mach_header(mdns_binary.read_bytes()) != 2:
                    raise ValueError(f"Expected the original ARM64 executable at {mdns_binary}")
                mdns_destination = root / mdns_program
                mdns_destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(mdns_binary, mdns_destination)
                manifest += f"100755\t0\t0\t{mdns_program}\n"
                mdns_job = dict(original_cache["LaunchDaemons"][mdns_key])
                for key in ("_LimitLoadFromBootMode", "LaunchEvents", "StartInterval", "JetsamProperties"):
                    mdns_job.pop(key, None)
                mdns_job["RunAtLoad"] = mdns_run
                mdns_job["KeepAlive"] = False
                test_cache["LaunchDaemons"][mdns_key] = mdns_job
                (root / mdns_key.lstrip("/")).write_bytes(plistlib.dumps(mdns_job, fmt=plistlib.FMT_BINARY))
            configd_program = "usr/libexec/configd"
            configd_binary = source / configd_program
            if mach_header(configd_binary.read_bytes()) != 2:
                raise ValueError(f"Expected the original ARM64 executable at {configd_binary}")
            configd_destination = root / configd_program
            configd_destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(configd_binary, configd_destination)
            manifest += f"100755\t0\t0\t{configd_program}\n"
            sc_source = source / "System/Library/SystemConfiguration"
            if sc_source.is_dir():
                for item in sorted(sc_source.rglob("*")):
                    if not item.is_file():
                        continue
                    relative = item.relative_to(source).as_posix()
                    target = root / relative
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(item, target)
                    manifest += f"100755\t0\t0\t{relative}\n"
            configd_job_path = "/System/Library/LaunchDaemons/com.apple.configd.plist"
            configd_job = dict(original_cache["LaunchDaemons"][configd_job_path])
            for key in ("LimitLoadToSessionType", "_ExponentialThrottling", "MinimalBootProfile"):
                configd_job.pop(key, None)
            configd_job["RunAtLoad"] = True
            configd_job["KeepAlive"] = False
            test_cache["LaunchDaemons"][configd_job_path] = configd_job
            (root / configd_job_path.lstrip("/")).write_bytes(plistlib.dumps(configd_job, fmt=plistlib.FMT_BINARY))
            if os.environ.get("NATRIUM_BACKBOARD") == "1":
                if os.environ.get("NATRIUM_RUNNINGBOARD") == "1":
                    job_path = "/System/Library/LaunchDaemons/com.apple.runningboardd.plist"
                    job = original_cache["LaunchDaemons"][job_path]
                    program = "usr/libexec/runningboardd"
                    binary = source / program
                    if (job["Program"] != "/" + program or not job["RunAtLoad"]
                            or not job["MachServices"]["com.apple.runningboard"]
                            or mach_header(binary.read_bytes()) != 2):
                        raise ValueError("Unexpected RunningBoard executable or launch job")
                    shutil.copyfile(binary, root / program)
                    manifest += f"100755\t0\t0\t{program}\n"
                    test_cache["LaunchDaemons"][job_path] = job
                    (root / job_path.lstrip("/")).write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
                    for relative in ("System/Library/RunningBoard/runningboardEntitlementsConfiguration.plist",
                                     "System/Library/PrivateFrameworks/RunningBoardServices.framework/framework.sb"):
                        data = (source / relative).read_bytes()
                        if not data:
                            raise ValueError(f"Empty RunningBoard configuration: {relative}")
                        if relative.endswith(".plist"):
                            plistlib.loads(data)
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        manifest += f"100644\t0\t0\t{relative}\n"
                    for framework in ("RunningBoard", "RunningBoardServices", "AssertionServices", "BoardServices"):
                        relative = f"System/Library/PrivateFrameworks/{framework}.framework/Info.plist"
                        data = (source / relative).read_bytes()
                        if plistlib.loads(data).get("CFBundleExecutable") != framework:
                            raise ValueError(f"Unexpected framework metadata: {relative}")
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        manifest += f"100644\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_CONTAINER_MANAGER") == "1":
                    manager_path = "/System/Library/LaunchDaemons/com.apple.containermanagerd.plist"
                    manager = dict(original_cache["LaunchDaemons"][manager_path])
                    # Exercise the original single-daemon configuration on the RAM var volume.
                    args = []
                    for arg in manager["ProgramArguments"]:
                        if isinstance(arg, dict):
                            if arg.get("#IfFeatureFlagEnabled") != "containermanagerd/user_system_split":
                                raise ValueError("Unexpected container manager feature flag")
                            arg = arg["#Else"]
                        args.append(arg)
                    if (args[0] != "/usr/libexec/containermanagerd" or "--runmode=normal" not in args
                            or "--system-container-mode=global" not in args
                            or not manager["MachServices"]["com.apple.containermanagerd"]):
                        raise ValueError("Unexpected container manager job")
                    manager["ProgramArguments"] = args
                    program = args[0].lstrip("/")
                    if mach_header((source / program).read_bytes()) != 2:
                        raise ValueError("Invalid container manager executable")
                    shutil.copyfile(source / program, root / program)
                    manifest += f"100755\t0\t0\t{program}\n"
                    test_cache["LaunchDaemons"][manager_path] = manager
                    (root / manager_path.lstrip("/")).write_bytes(plistlib.dumps(manager, fmt=plistlib.FMT_BINARY))
                    relative = "System/Library/PrivateFrameworks/MobileContainerManager.framework/Info.plist"
                    if (source / relative).is_file():
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(source / relative, root / relative)
                        manifest += f"100644\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_PRESENT") == "1":
                    raise ValueError("Do not compete with backboardd for the display")
                job_path = "/System/Library/LaunchDaemons/com.apple.backboardd.plist"
                job = original_cache["LaunchDaemons"][job_path]
                program = "usr/libexec/backboardd"
                binary = source / program
                if (job["ProgramArguments"] != ["/" + program] or job["UserName"] != "mobile"
                        or not job["RunAtLoad"] or not job["MachServices"]["com.apple.CARenderServer"]
                        or mach_header(binary.read_bytes()) != 2):
                    raise ValueError("Unexpected backboardd job or executable")
                if os.environ.get("NATRIUM_BACKBOARD_ON_DEMAND") == "1":
                    job = dict(job, RunAtLoad=False, KeepAlive=False)
                shutil.copyfile(binary, root / program)
                manifest += f"100755\t0\t0\t{program}\n"
                test_cache["LaunchDaemons"][job_path] = job
                (root / job_path.lstrip("/")).write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
                (root / "private/etc").mkdir(parents=True, exist_ok=True)
                (root / "private/etc/natrium-backboard").touch()
                manifest += "100644\t0\t0\tprivate/etc/natrium-backboard\n"
                if os.environ.get("NATRIUM_ATTENTION_FILTER") == "1":
                    if not job["MachServices"].get("com.apple.AttentionAwareness"):
                        raise ValueError("Missing backboard attention service")
                    # The executable lives in the dyld cache; the HID scanner
                    # discovers its factory from the original on-disk bundle.
                    plugin = "System/Library/HIDPlugins/AttentionAwarenessFilter.plugin"
                    for relative, digest in (
                        (f"{plugin}/Info.plist", "e7e8cdb76746f8225838fa8b380bc12910d160b1ecb663cee0be71aeda92549e"),
                        (f"{plugin}/_CodeSignature/CodeResources", "3c727b0f043e463c0227db49cef54c5567715986d08a46c98923c9bb73585e5a"),
                        ("System/Library/PrivateFrameworks/AttentionAwareness.framework/Info.plist",
                         "e18b50c198112652cc63d03f68b92e6c41b86e4b3ce19a27a8659f96f96ee2bb"),
                    ):
                        data = (source / relative).read_bytes()
                        if hashlib.sha256(data).hexdigest() != digest:
                            raise ValueError(f"Unexpected HID plugin resource: {relative}")
                        if relative == f"{plugin}/Info.plist":
                            config = plistlib.loads(data)
                            if (config["CFBundleExecutable"] != "AttentionAwarenessFilter" or
                                    "AttentionServiceEventFilterFactory" not in config["CFPlugInFactories"].values()):
                                raise ValueError("Missing attention filter factory")
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        manifest += f"100644\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_BACKBOARD_EVENTS") == "1":
                    relative = "System/Library/BackBoard/EventProcessorConfiguration.plist"
                    data = (source / relative).read_bytes()
                    config = plistlib.loads(data)
                    if not isinstance(config, (dict, list)) or not config:
                        raise ValueError("Invalid BackBoard event processor configuration")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    manifest += f"100644\t0\t0\t{relative}\n"
                for framework in ("BackBoardServices", "GraphicsServices", "FrontBoardServices",
                                  "BaseBoard", "QuartzCore", "CoreFoundation"):
                    group = "Frameworks" if framework in ("QuartzCore", "CoreFoundation") else "PrivateFrameworks"
                    relative = f"System/Library/{group}/{framework}.framework/Info.plist"
                    data = (source / relative).read_bytes()
                    if plistlib.loads(data).get("CFBundleExecutable") != framework:
                        raise ValueError(f"Unexpected framework metadata: {relative}")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    manifest += f"100644\t0\t0\t{relative}\n"
            if os.environ.get("NATRIUM_SPRINGBOARD") == "1":
                for service in ("backboardd", "runningboardd", "containermanagerd"):
                    if f"/System/Library/LaunchDaemons/com.apple.{service}.plist" not in test_cache["LaunchDaemons"]:
                        raise ValueError(f"Missing SpringBoard dependency: {service}")
                bundle = "System/Library/CoreServices/SpringBoard.app"
                if os.environ.get("NATRIUM_LSD") == "1":
                    job_path = "/System/Library/LaunchDaemons/com.apple.lsd.plist"
                    job = original_cache["LaunchDaemons"][job_path]
                    program = "usr/libexec/lsd"
                    binary = (source / program).read_bytes()
                    if (job["ProgramArguments"] != ["/" + program] or job["UserName"] != "mobile"
                            or not job["MachServices"]["com.apple.lsd.mapdb"] or mach_header(binary) != 2):
                        raise ValueError("Unexpected LaunchServices daemon")
                    (root / program).write_bytes(binary)
                    manifest += f"100755\t0\t0\t{program}\n"
                    test_cache["LaunchDaemons"][job_path] = job
                    (root / job_path.lstrip("/")).write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
                    (root / "Applications").mkdir(exist_ok=True)
                    relative = "System/Library/Frameworks/CoreServices.framework/Info.plist"
                    data = (source / relative).read_bytes()
                    if plistlib.loads(data).get("CFBundleExecutable") != "CoreServices":
                        raise ValueError("Unexpected CoreServices metadata")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    manifest += f"100644\t0\t0\t{relative}\n"
                for flag, owner, name, identifier in (
                    ("NATRIUM_DATAMIGRATOR", "DataMigration", "com.apple.datamigrator", "com.apple.datamigrator"),
                    ("NATRIUM_SB_RENDERER", "PaperBoardUI", "SBRendererService", "com.apple.springboard.SBRendererService"),
                ):
                    if os.environ.get(flag) != "1":
                        continue
                    framework = f"System/Library/PrivateFrameworks/{owner}.framework"
                    service = f"{framework}/XPCServices/{name}.xpc"
                    executable = f"{service}/{name}"
                    metadata = plistlib.loads((source / service / "Info.plist").read_bytes())
                    if (metadata.get("CFBundleIdentifier") != identifier
                            or metadata.get("CFBundleExecutable") != name
                            or mach_header((source / executable).read_bytes()) != 2):
                        raise ValueError(f"Unexpected {owner} XPC bundle")
                    resources = [framework + "/Info.plist", service + "/Info.plist",
                                 service + "/_CodeSignature/CodeResources", executable]
                    if owner == "PaperBoardUI":
                        resources.extend([framework + "/homeScreenLegibility.materialrecipe",
                                          framework + "/WallpaperLuminanceMap.png",
                                          service + "/WallpaperLuminanceMap.png"])
                        resources.extend(f"{framework}/bokehCircle{suffix}.png"
                                         for suffix in ("", "_2", "_4", "_6", "_8", "_12", "_15", "_20"))
                    for relative in resources:
                        data = (source / relative).read_bytes()
                        if not data:
                            raise ValueError(f"Empty {owner} resource: {relative}")
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        mode = "100755" if relative == executable else "100644"
                        manifest += f"{mode}\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_SFUI") in ("1", "latin"):
                    relative = "System/Library/Fonts/CoreUI/SFUI.ttf"
                    entries = json.loads((source.parent / "ios165-font-files.json").read_text(encoding="utf-8"))
                    data = (source.parent / "ios165-font-source" / relative).read_bytes()
                    if data[:4] not in (b"ttcf", b"\0\1\0\0", b"OTTO") or hashlib.sha256(data).hexdigest() != entries[relative]:
                        raise ValueError("Unexpected SFUI font")
                    if os.environ["NATRIUM_SFUI"] == "latin":
                        proof = json.loads((source.parent / "ios165-sfui-latin.json").read_text())
                        data = (source.parent / "ios165-sfui-latin.ttf").read_bytes()
                        if proof["source"] != entries[relative] or hashlib.sha256(data).hexdigest() != proof["subset"]:
                            raise ValueError("Invalid SFUI subset")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    manifest += f"100644\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_COREEMOJI") == "1":
                    directory = "System/Library/PrivateFrameworks/CoreEmoji.framework"
                    entries = json.loads((source.parent / "ios165-coreemoji-files.json").read_text(encoding="utf-8"))
                    info = f"{directory}/Info.plist"
                    if info not in entries:
                        raise ValueError("Missing CoreEmoji bundle metadata")
                    for relative, digest in sorted(entries.items()):
                        name = relative.removeprefix(directory + "/")
                        if not name or name.startswith(".") or any(c in name for c in "/\\:\r\n\t"):
                            raise ValueError(f"Invalid CoreEmoji resource path: {relative}")
                        if relative != f"{directory}/{name}":
                            raise ValueError("Unexpected CoreEmoji bundle location")
                        data = (source / relative).read_bytes()
                        if not data or hashlib.sha256(data).hexdigest() != digest:
                            raise ValueError(f"Unexpected CoreEmoji resource: {relative}")
                        if relative == info and plistlib.loads(data).get("CFBundleIdentifier") != "com.apple.CoreEmoji":
                            raise ValueError("Unexpected CoreEmoji identifier")
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        manifest += f"100644\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_ADDRESSBOOK") == "1":
                    directory = "System/Library/PrivateFrameworks/AddressBookLegacy.framework"
                    entries = json.loads((source.parent / "ios165-contacts-files.json").read_text(encoding="utf-8"))
                    defaults = [f"{directory}/{prefix}ABLocalizableDefaults.plist"
                                for prefix in ("en.lproj/", "English.lproj/", "")]
                    selected = [name for name in defaults if name in entries]
                    if not selected:
                        raise ValueError("Missing original AddressBookLegacy defaults")
                    for relative in [f"{directory}/Info.plist", *selected]:
                        data = (source / relative).read_bytes()
                        if hashlib.sha256(data).hexdigest() != entries[relative]:
                            raise ValueError(f"Unexpected AddressBookLegacy resource: {relative}")
                        metadata = plistlib.loads(data)
                        if not isinstance(metadata, dict) or not metadata:
                            raise ValueError(f"Invalid AddressBookLegacy dictionary: {relative}")
                        if relative.endswith("/Info.plist") and metadata.get("CFBundleIdentifier") != "com.apple.AddressBookLegacy":
                            raise ValueError("Unexpected AddressBookLegacy identifier")
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        manifest += f"100644\t0\t0\t{relative}\n"
                if os.environ.get("NATRIUM_UIKIT_INDEX") == "1":
                    index = source.parent / "ios165-sectionindex-files.json"
                    entries = json.loads(index.read_text(encoding="utf-8"))
                    found = False
                    for directory in ("System/Library/Frameworks/UIKit.framework",
                                      "System/Library/PrivateFrameworks/UIKitCore.framework"):
                        for suffix in ("Info.plist", "en.lproj/UITableViewLocalizedSectionIndex.plist",
                                       "English.lproj/UITableViewLocalizedSectionIndex.plist",
                                       "UITableViewLocalizedSectionIndex.plist"):
                            relative = f"{directory}/{suffix}"
                            if relative not in entries and suffix != "Info.plist":
                                continue
                            data = (source / relative).read_bytes()
                            if hashlib.sha256(data).hexdigest() != entries[relative]:
                                raise ValueError(f"Unexpected UIKit resource: {relative}")
                            if suffix != "Info.plist":
                                table = plistlib.loads(data)
                                if not all(table.get(key) for key in ("UICollationKey", "UISectionTitles",
                                                                     "UISectionStartStrings", "UIIndexTitles")):
                                    raise ValueError(f"Incomplete UIKit section index: {relative}")
                                found = True
                            (root / relative).parent.mkdir(parents=True, exist_ok=True)
                            (root / relative).write_bytes(data)
                            manifest += f"100644\t0\t0\t{relative}\n"
                    if not found:
                        raise ValueError("No original UIKit section index")
                if os.environ.get("NATRIUM_IMAGE_TYPES") == "1":
                    relative = "System/Library/CoreServices/MobileCoreTypes.bundle/Info.plist"
                    data = (source / relative).read_bytes()
                    if hashlib.sha256(data).hexdigest() != "a1496f0e047d0619baec5bb8efce03c7260ef304135102280b2bf453ce89836d":
                        raise ValueError("Unexpected MobileCoreTypes metadata")
                    types = {item.get("UTTypeIdentifier") for item in plistlib.loads(data)["UTExportedTypeDeclarations"]}
                    if not {"public.image", "public.png", "public.jpeg"} <= types:
                        raise ValueError("Missing image type declarations")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    manifest += f"100644\t0\t0\t{relative}\n"
                for flag, catalog, owners in (
                    ("ICON", "mobileicons", ("MobileIcons",)),
                    ("IMAGE", "image", ("ImageIO", "WallpaperKit", "SpringBoardHome")),
                ):
                    if os.environ.get(f"NATRIUM_{flag}_RESOURCES") != "1":
                        continue
                    index = source.parent / f"ios165-{catalog}-files.json"
                    entries = json.loads(index.read_text(encoding="utf-8"))
                    dirs = ["System/Library/" + ("Frameworks/" if owner == "ImageIO" else "PrivateFrameworks/")
                            + owner + ".framework" for owner in owners]
                    if not all(d + "/Info.plist" in entries for d in dirs):
                        raise ValueError(f"Incomplete {catalog} resource index")
                    if flag == "ICON":
                        if not any(Path(k).name.startswith("DefaultIcon") for k in entries):
                            raise ValueError("Missing MobileIcons DefaultIcon")
                        entries["System/Library/PrivateFrameworks/IconServices.framework/Info.plist"] = (
                            "190432fedcaceb4ea749cbcf9d3762131ea130159621ce0aa61947d9917470d6")
                        dirs.append("System/Library/PrivateFrameworks/IconServices.framework")
                    for relative, digest in sorted(entries.items()):
                        if relative.startswith("System/Library/Frameworks/ImageIO.framework/PlugIns/"):
                            continue  # The importer extension is a separate executable.
                        path = Path(relative)
                        if path.parent.as_posix() not in dirs or path.as_posix() != relative or ":" in relative:
                            raise ValueError(f"Invalid resource path: {relative}")
                        data = (source / relative).read_bytes()
                        if not data or hashlib.sha256(data).hexdigest() != digest:
                            raise ValueError(f"Unexpected resource: {relative}")
                        (root / relative).parent.mkdir(parents=True, exist_ok=True)
                        (root / relative).write_bytes(data)
                        manifest += f"100644\t0\t0\t{relative}\n"
                cc = "System/Library/PrivateFrameworks/ControlCenterServices.framework"
                for name, digest in (
                    ("Info.plist", "2ac40d2b447282524d0f3804f63a9c8fee5349de27cd7da748904785c89fb380"),
                    ("ModuleAllowedList.plist", "de2f3693a2827d47ae54a63597755163d7f3a6e359cc83a190ea8fe62d6575a4"),
                ):
                    relative = f"{cc}/{name}"
                    data = (source / relative).read_bytes()
                    if hashlib.sha256(data).hexdigest() != digest or not plistlib.loads(data):
                        raise ValueError(f"Unexpected ControlCenterServices resource: {name}")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    manifest += f"100644\t0\t0\t{relative}\n"
                program = bundle + "/SpringBoard"
                job_path = "/System/Library/LaunchDaemons/com.apple.SpringBoard.plist"
                job = original_cache["LaunchDaemons"][job_path]
                files = json.loads((source.parent / "ios165-springboard-files.json").read_text())
                info = bundle + "/Info.plist"
                if (job["ProgramArguments"] != ["/" + program] or job["UserName"] != "mobile"
                        or not job["RunAtLoad"] or program not in files or info not in files
                        or mach_header((source / program).read_bytes()) != 2
                        or plistlib.loads((source / info).read_bytes())["CFBundleIdentifier"] != job["CFBundleIdentifier"]):
                    raise ValueError("Unexpected SpringBoard bundle or launch job")
                for relative, digest in files.items():
                    if (not relative.startswith(bundle + "/") or ".." in relative.split("/")
                            or any(c in relative for c in "\\:\r\n\t")):
                        raise ValueError("Invalid SpringBoard bundle path")
                    data = (source / relative).read_bytes()
                    if hashlib.sha256(data).hexdigest() != digest:
                        raise ValueError(f"SpringBoard hash mismatch: {relative}")
                    (root / relative).parent.mkdir(parents=True, exist_ok=True)
                    (root / relative).write_bytes(data)
                    extension = bundle + "/PlugIns/SpringBoardDiagnosticExtension.appex/SpringBoardDiagnosticExtension"
                    mode = "100755" if relative in (program, extension) else "100644"
                    manifest += f"{mode}\t0\t0\t{relative}\n"
                test_cache["LaunchDaemons"][job_path] = job
                (root / job_path.lstrip("/")).write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
            prefs_hook = os.environ.get("NATRIUM_PREFS_HOOK")
            if prefs_hook:
                hook_binary = Path(prefs_hook)
                if mach_header(hook_binary.read_bytes()) != 6:
                    raise ValueError(f"Expected an ARM64 preference hook dylib at {hook_binary}")
                (root / "usr/lib").mkdir(parents=True, exist_ok=True)
                shutil.copyfile(hook_binary, root / "usr/lib/natrium-prefs-hook.dylib")
                manifest += "100755\t0\t0\tusr/lib/natrium-prefs-hook.dylib\n"
                hook_job_path = "/System/Library/LaunchDaemons/org.hakios.natrium.prefs-hook.plist"
                hook_job = {
                    "Label": "org.hakios.natrium.prefs-hook",
                    "ProgramArguments": ["/sbin/fsck_apfs"],
                    "RunAtLoad": True,
                    "KeepAlive": False,
                }
                test_cache["LaunchDaemons"][hook_job_path] = hook_job
                (root / "System/Library/LaunchDaemons").mkdir(parents=True, exist_ok=True)
                (root / hook_job_path.lstrip("/")).write_bytes(plistlib.dumps(hook_job, fmt=plistlib.FMT_BINARY))
            cache_target.write_bytes(plistlib.dumps(test_cache, fmt=plistlib.FMT_BINARY))
            (root / "private/etc").mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source / "private/etc/notify.conf", root / "private/etc/notify.conf")
            manifest += "100644\t0\t0\tprivate/etc/notify.conf\n"
            (root / "private/etc/hosts").write_text(
                "127.0.0.1 localhost\n::1 localhost\n", encoding="ascii")
            manifest += "100644\t0\t0\tprivate/etc/hosts\n"
            (root / "Library/Preferences").mkdir(parents=True, exist_ok=True)
            (root / "Library/Caches").mkdir(parents=True, exist_ok=True)
            if os.environ.get("NATRIUM_CA_DIRECTORY") == "1":
                # Test the original framework's absolute directory on the RAM root.
                manifest += "040755\t263\t263\tLibrary/CoreAnalytics\n"
            (root / "private/etc/natrium-native-logd-test").touch()
        notify_probe = os.environ.get("NATRIUM_NOTIFY_PROBE")
        if notify_probe:
            binary = Path(notify_probe)
            if mach_header(binary.read_bytes()) != 2:
                raise ValueError(f"Expected an ARM64 notify probe at {binary}")
            target = "usr/libexec/natrium-notify-probe"
            shutil.copyfile(binary, root / target)
            manifest += f"100755\t0\t0\t{target}\n"
            job_path = "System/Library/LaunchDaemons/org.hakios.natrium.notify-probe.plist"
            job = {
                "Label": "org.hakios.natrium.notify-probe",
                "ProgramArguments": ["/" + target],
                "RunAtLoad": True,
                "StandardOutPath": "/dev/console",
                "StandardErrorPath": "/dev/console",
            }
            (root / job_path).write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
            data = plistlib.loads(cache_target.read_bytes())
            data["LaunchDaemons"]["/" + job_path] = job
            cache_target.write_bytes(plistlib.dumps(data, fmt=plistlib.FMT_BINARY))
        graphics_probe = os.environ.get("NATRIUM_GRAPHICS_PROBE")
        if graphics_probe:
            binary = Path(graphics_probe)
            if mach_header(binary.read_bytes()) != 2:
                raise ValueError(f"Expected an ARM64 graphics executable at {binary}")
            target = "bin/natrium-graphics-probe"
            shutil.copyfile(binary, root / target)
            manifest += f"100755\t0\t0\t{target}\n"
            if os.environ.get("NATRIUM_PRESENT") == "1":
                (root / "private/etc/natrium-present").touch()
        prefs_probe = os.environ.get("NATRIUM_PREFS_PROBE")
        if prefs_probe:
            binary = Path(prefs_probe)
            if mach_header(binary.read_bytes()) != 2:
                raise ValueError(f"Expected an ARM64 preferences probe at {binary}")
            target = "bin/natrium-prefs-probe"
            (root / target).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(binary, root / target)
            manifest += f"100755\t0\t0\t{target}\n"
        manifest += "120777\t0\t0\tsbin/fsck_apfs\t../System/Library/Filesystems/apfs.fs/fsck_apfs\n"
        manifest += "120777\t0\t0\tsbin/mount_apfs\t../System/Library/Filesystems/apfs.fs/mount_apfs\n"
        for directory in ("private/var/run", "private/var/log", "private/var/db",
                          "private/etc", "System/Library/LaunchDaemons"):
            (root / directory).mkdir(parents=True, exist_ok=True)
        manifest += "120777\t0\t0\tvar\tprivate/var\n120777\t0\t0\ttmp\tprivate/var/tmp\n"
        (root / "tmp").rmdir()
        (root / "private/var/tmp").mkdir()
        (root / "etc/natrium-launchd-test").touch()
        compatibility = bootstrap / "natrium-task-ports.dylib"
        if compatibility.exists():
            if mach_header(compatibility.read_bytes()) != 6:
                raise ValueError("Expected an ARM64 compatibility dylib")
            shutil.copyfile(compatibility, root / "usr/lib/natrium-task-ports.dylib")
            manifest += "100755\t0\t0\tusr/lib/natrium-task-ports.dylib\n"
        for name in ("passwd", "master.passwd", "group"):
            account_file = bootstrap / "private/etc" / name
            if not account_file.is_file():
                raise ValueError(f"Missing original account database at {account_file}")
            shutil.copyfile(account_file, root / "private/etc" / name)
        for name in ("natrium-runtime-smoke", "natrium-launchd-test"):
            shutil.move(root / "etc" / name, root / "private/etc" / name)
        (root / "etc").rmdir()
        manifest += "120777\t0\t0\tetc\tprivate/etc\n"
    options = []
    langid = os.environ.get("NATRIUM_LANGID") == "1"
    if langid:
        if not icu_source or Path(icu_source).stat().st_size < 10_000_000:
            raise ValueError("Language identification requires the full compressed ICU root")
        relative = "usr/share/langid/langid.inv"
        data = (Path(os.environ["NATRIUM_NATIVE_LOGD_DIR"]) / relative).read_bytes()
        if hashlib.sha256(data).hexdigest() != "04b2c04c1117c7e561b2402a1a72d3ad46e2234b2c82d8cdab16ef0e8b23f432":
            raise ValueError("Unexpected iOS 16.5 language identification data")
        (root / relative).parent.mkdir(parents=True, exist_ok=True)
        (root / relative).write_bytes(data)
        manifest += f"100644\t0\t0\t{relative}\n"
    if icu_source:
        original = Path(icu_source)
        if original.name != "icudt70l.dat" or original.stat().st_size < 32:
            raise ValueError("Expected iOS 16.5 ICU 70 data")
        relative = "usr/share/icu/icudt70l.dat"
        target = root / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(original, target)
        manifest += f"100644\t0\t0\t{relative}\n"
        if original.stat().st_size >= 10_000_000:
            options.append("-z")
            plain = ("sbin", "bin", "usr/lib", "private", "System/Library/Filesystems")
            if langid:
                options.extend(["--slack", "32"])
                plain = ("usr/lib",)
            for directory in plain:
                options.extend(["--plain", directory])
    modes.write_text(manifest, encoding="utf-8", newline="\n")
    output = work / "ramdisk.apfs"
    subprocess.run([sys.executable, str(tools / "mkapfs.py"), "-o", str(output), *options,
                    f"Root={root},manifest={modes}"], check=True)
    if icu_source:
        test = Container(str(output))
        try:
            volume = pick_volume(test, "Root")
            if os.environ.get("NATRIUM_NO_LOGD_HELPER_JOB") == "1":
                cache = volume.inode(volume.lookup("/System/Library/xpc/launchd.plist")[0]).contents()
                labels = {job.get("Label") for job in plistlib.loads(cache)["LaunchDaemons"].values()}
                if "com.apple.logd_helper" in labels or "com.apple.logd" not in labels:
                    raise ValueError("Unexpected logging jobs in diagnostic root")
            for item in root.rglob("*"):
                if not item.is_file():
                    continue
                name = "/" + item.relative_to(root).as_posix()
                hit = volume.lookup(name)
                if not hit or volume.inode(hit[0]).contents() != item.read_bytes():
                    raise ValueError(f"APFS readback mismatch: {name}")
        finally:
            test.close()
    return output.read_bytes()


def pack(boot, composed, kernel, dtb, ramdisk):
    original = boot.read_bytes()
    page = unpack("I", original, 36)[0]
    if unpack("I", original, 16)[0] or unpack("I", original, 24)[0]:
        raise ValueError("Expected an Android boot header with empty second stage and ramdisk")
    entries = bytearray()
    for name, value in ((b"kernel", kernel), (b"ramdisk", ramdisk)):
        entries.extend(struct.pack("<16sII", name, len(value), 0))
        entries.extend(value.ljust(align(len(value), 16), b"\0"))
    entries.extend(bytes(24))
    payload = struct.pack("<4sI", b"XNUP", len(entries)) + entries
    raw = composed[:PAYLOAD_BASE] + payload
    if BASE + len(raw) > ABOOT_DTB:
        raise ValueError(f"XNUP would overlap the aboot DTB by {BASE + len(raw) - ABOOT_DTB:,} bytes")
    blob = gzip.compress(raw, mtime=0) + dtb
    header = bytearray(original[:page])
    struct.pack_into("<I", header, 8, len(blob))
    header[576:596] = hashlib.sha1(blob + struct.pack("<III", len(blob), 0, 0)).digest()
    return header + blob.ljust(align(len(blob), page), b"\0")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("base", type=Path)
    parser.add_argument("apfs_tools", type=Path)
    parser.add_argument("dyld", type=Path)
    parser.add_argument("probe", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--runtime-root", type=Path)
    args = parser.parse_args()
    composed, kernel, dtb, base_root = image_contents(args.base)
    budget = (ABOOT_DTB - BASE - PAYLOAD_BASE - 80 - align(len(kernel), 16)) & -16
    supplied = args.dyld.stat().st_size + args.probe.stat().st_size
    supplied += sum(file.stat().st_size for _, folder in runtime_folders(args.runtime_root)
                    for file in folder.rglob("*") if file.is_file())
    if supplied > budget:
        raise SystemExit(f"Runtime files need {supplied:,} bytes before APFS overhead; "
                         f"the XNUP ramdisk limit is {budget:,} bytes")
    with TemporaryDirectory() as temporary:
        ramdisk = build_root(base_root, args.dyld, args.probe, args.runtime_root,
                             args.apfs_tools, Path(temporary))
        result = pack(args.base, composed, kernel, dtb, ramdisk)
        args.output.write_bytes(result)
    end_composed, end_kernel, end_dtb, end_root = image_contents(args.output)
    assert end_composed[:PAYLOAD_BASE] == composed[:PAYLOAD_BASE]
    assert (end_kernel, end_dtb, end_root) == (kernel, dtb, ramdisk)
    print(f"Verified local package, APFS {len(ramdisk):,} bytes")
    print(f"SHA-256 {hashlib.sha256(result).hexdigest()}")
