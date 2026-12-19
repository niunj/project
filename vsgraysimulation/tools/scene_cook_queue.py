#!/usr/bin/env python3
"""Shared-filesystem queue for the scene_package CPU compiler.

Workers share a project root and a queue on a filesystem with flock and atomic
directory rename semantics. Use the same authorized service account on each
worker, immutable inputs, and --dependency for additional inputs within the
project root. Workers choose their own compiler.
"""

import argparse
from contextlib import contextmanager
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time


JOB_ID = re.compile(r"[a-f0-9]{64}")


def encode(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=False, separators=(",", ":")).encode()


def digest(value):
    return hashlib.sha256(encode(value)).hexdigest()


def file_digest(path):
    def identity(info):
        return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns

    before = path.lstat()
    if not stat.S_ISREG(before.st_mode):
        raise ValueError(f"not a regular input file: {path}")
    content = hashlib.sha256()
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), "rb") as stream:
        if identity(before) != identity(os.fstat(stream.fileno())):
            raise ValueError(f"input changed while opening: {path}")
        for block in iter(lambda: stream.read(1 << 20), b""):
            content.update(block)
        if identity(before) != identity(path.lstat()):
            raise ValueError(f"input changed while hashing: {path}")
    return content.hexdigest()


def sync_dir(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def write_json(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            stream.write(encode(data) + b"\n")
            stream.flush()
            os.fsync(stream.fileno())
            os.replace(temporary, path)
            sync_dir(path.parent)
        finally:
            temporary.unlink(missing_ok=True)


class Queue:
    def __init__(self, root, queue, create):
        self.root = root.resolve(strict=True)
        if not self.root.is_dir():
            raise ValueError("project root must be a directory")
        self.path = self.under_root(queue)
        if self.path == self.root:
            raise ValueError("queue needs its own directory")
        if create:
            self.path.mkdir(parents=True, exist_ok=True)
        for name in ("jobs", "states", "locks", "staging", "artifacts", "logs"):
            child = self.under_root(self.path / name)
            if create:
                child.mkdir(exist_ok=True)

    def under_root(self, value):
        path = self.root / Path(value)
        if ".." in path.parts or not path.is_relative_to(self.root) or path.resolve() != path:
            raise ValueError(f"path must stay inside the project root without symlinks: {value}")
        return path

    def relative(self, value):
        return self.under_root(value).relative_to(self.root).as_posix()

    def input_digest(self, topic, source, dependencies):
        root_dir = self.under_root(source)
        topic_path = self.under_root(topic)
        if not root_dir.is_dir() or not topic_path.is_file():
            raise ValueError("source-dir must exist and topic must be a file")
        entries = {}

        def rule(path):
            full = self.under_root(path)
            if full.is_relative_to(self.path) or self.path.is_relative_to(full):
                raise ValueError(f"input must be separate from the queue: {path}")
            return full

        def dependency(path):
            full = rule(path)
            if full in entries:
                return
            if full.is_dir():
                entries[full] = None
                for child in sorted(full.iterdir()):
                    dependency(child)
            else:
                entries[full] = file_digest(full)

        for value in (root_dir, topic_path, *dependencies):
            dependency(value)
        return digest([[self.relative(path), content] for path, content in sorted(entries.items())])

    def job_file(self, job):
        return self.path / "jobs" / f"{job}.json"

    def state_file(self, job):
        return self.path / "states" / f"{job}.json"

    def artifact(self, job):
        return self.path / "artifacts" / job

    def read_job(self, job):
        if not JOB_ID.fullmatch(job):
            raise ValueError("invalid job ID")
        spec = json.loads(self.under_root(self.job_file(job)).read_text())
        strings = ("topic", "source_dir", "inputs_sha256", "compiler_sha256")
        if (not isinstance(spec, dict) or set(spec) != {*strings, "kind", "terrain_pages", "dependencies"}
                or spec["kind"] != "scene-package-cook-v1"
                or not all(isinstance(spec[key], str) for key in strings)
                or type(spec["terrain_pages"]) is not bool or not isinstance(spec["dependencies"], list)
                or not all(isinstance(key, str) for key in spec["dependencies"])
                or not all(JOB_ID.fullmatch(spec[key]) for key in ("inputs_sha256", "compiler_sha256"))
                or digest(spec) != job):
            raise ValueError(f"invalid scene cook job: {job}")
        return spec

    def read_state(self, job):
        path = self.under_root(self.state_file(job))
        if path.is_file():
            return json.loads(path.read_text())
        return {"state": "queued", "attempt": 0}

    @contextmanager
    def locked(self, job, blocking=False):
        path = self.under_root(self.path / "locks" / f"{job}.lock")
        fd = os.open(path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o660)
        try:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | (0 if blocking else fcntl.LOCK_NB))
            except BlockingIOError:
                yield None
            else:
                # Close the shared open-file description, rather than explicitly
                # unlocking it, if a killed worker's child still has a copy.
                yield fd
        finally:
            os.close(fd)

    def job_ids(self):
        jobs = tuple(self.under_root(self.path / "jobs").glob("*.json"))
        return (file.stem for file in sorted(jobs, key=lambda path: (path.lstat().st_mtime_ns, path.name))
                if JOB_ID.fullmatch(file.stem))

    def status(self, job):
        spec = self.read_job(job)
        state = self.read_state(job)
        receipt = self.under_root(self.artifact(job) / "receipt.json")
        if receipt.is_file():
            published = json.loads(receipt.read_text())
            package = self.under_root(self.artifact(job) / "scene.vsimscene")
            if (published.get("job_id") != job or published.get("state") != "succeeded"
                    or published.get("package") != self.relative(package)
                    or not self.under_root(self.artifact(job) / "scene.vsimscene.data").is_dir()
                    or file_digest(package) != published.get("manifest_sha256")):
                raise ValueError(f"invalid publication receipt: {job}")
            state = published
        return {"job_id": job, "topic": spec["topic"], "inputs_sha256": spec["inputs_sha256"],
                "compiler_sha256": spec["compiler_sha256"], **state}

    def submit(self, args, compiler):
        topic, source = map(self.relative, (args.topic, args.source_dir))
        dependencies = sorted({self.relative(path) for path in args.dependency})
        spec = {"kind": "scene-package-cook-v1", "topic": topic, "source_dir": source,
                "terrain_pages": args.terrain_pages, "dependencies": dependencies,
                "inputs_sha256": self.input_digest(topic, source, dependencies),
                "compiler_sha256": file_digest(compiler)}
        job = digest(spec)
        with self.locked(job, blocking=True):
            path = self.under_root(self.job_file(job))
            if not path.exists():
                write_json(path, spec)
        return self.status(job)

    def retry(self, job):
        self.read_job(job)
        with self.locked(job) as fd:
            if fd is None or self.status(job)["state"] != "failed":
                raise ValueError("retry requires an unlocked failed job")
            state = self.read_state(job)
            write_json(self.state_file(job), {"state": "queued", "attempt": state["attempt"]})
        return self.status(job)

    def cook(self, job, spec, compiler, node, fd):
        state = self.read_state(job)
        abandoned = state["state"] == "running"
        attempt = state["attempt"] + 1
        log_path = self.path / "logs" / f"{job}.{attempt}.log"
        started = time.time()
        state = {"state": "running", "attempt": attempt, "node": node, "started": started,
                 "log": self.relative(log_path)}
        write_json(self.state_file(job), state)

        def check_inputs():
            current = self.input_digest(spec["topic"], spec["source_dir"], spec["dependencies"])
            if current != spec["inputs_sha256"] or file_digest(compiler) != spec["compiler_sha256"]:
                raise ValueError("inputs or compiler no longer match the submitted revision")

        try:
            if abandoned:
                # The compiler inherited the parent's flock. Reaching this
                # point proves no prior process can still write these files.
                for directory in (self.path / "staging").glob(f"{job}.*"):
                    if directory.is_dir() and not directory.is_symlink():
                        shutil.rmtree(directory)
            check_inputs()
            topic = self.under_root(spec["topic"])
            with tempfile.TemporaryDirectory(prefix=f"{job}.", dir=self.path / "staging") as directory:
                staged = Path(directory)
                package = staged / "scene.vsimscene"
                options = ["--terrain-pages"] if spec["terrain_pages"] else []
                with log_path.open("xb") as log:
                    subprocess.run([compiler, "pack", topic, package, *options], cwd=self.root,
                                   stdout=log, stderr=subprocess.STDOUT, pass_fds=(fd,), check=True)
                    subprocess.run([compiler, "inspect", package], cwd=self.root, stdout=subprocess.DEVNULL,
                                   stderr=log, pass_fds=(fd,), check=True)
                if not (staged / "scene.vsimscene.data").is_dir():
                    raise ValueError("scene_package did not emit its asset directory")
                check_inputs()
                output = self.artifact(job)
                state.update(state="succeeded", elapsed_seconds=time.time() - started,
                             package=self.relative(output / package.name), manifest_sha256=file_digest(package))
                write_json(staged / "receipt.json", {"job_id": job, **state})
                staged.rename(output)
                sync_dir(output.parent)
        except (OSError, ValueError, subprocess.CalledProcessError) as error:
            # A completed atomic publication is recoverable even if writing
            # its convenience status record failed.
            if (self.artifact(job) / "receipt.json").is_file():
                return self.status(job)
            state.update(state="failed", elapsed_seconds=time.time() - started, error=str(error))
        write_json(self.state_file(job), state)
        return self.status(job)

    def work_one(self, compiler, node):
        compiler_hash = None
        for job in self.job_ids():
            if self.read_state(job)["state"] not in ("queued", "running"):
                continue
            spec = self.read_job(job)
            if compiler_hash is None:
                compiler_hash = file_digest(compiler)
            if spec["compiler_sha256"] != compiler_hash:
                continue
            with self.locked(job) as fd:
                if fd is not None and self.status(job)["state"] in ("queued", "running"):
                    return self.cook(job, spec, compiler, node, fd)
        return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="command", required=True)
    for name in ("submit", "worker", "status", "retry"):
        mode = modes.add_parser(name)
        mode.add_argument("--project-root", type=Path, required=True)
        mode.add_argument("--queue", type=Path, required=True)
        if name in ("submit", "worker"):
            mode.add_argument("--compiler", type=Path, required=True)
        if name in ("status", "retry"):
            mode.add_argument("--job", required=name == "retry")
        if name == "submit":
            mode.add_argument("--source-dir", type=Path, required=True)
            mode.add_argument("--topic", type=Path, required=True)
            mode.add_argument("--dependency", type=Path, action="append", default=[])
            mode.add_argument("--terrain-pages", action="store_true")
        if name == "worker":
            mode.add_argument("--node", required=True)
            mode.add_argument("--once", action="store_true")
    args = parser.parse_args()
    emit = lambda value: print(encode(value).decode(), flush=True)
    try:
        queue = Queue(args.project_root, args.queue, args.command != "status")
        if args.command in ("submit", "worker"):
            compiler = queue.under_root(args.compiler)
            if not compiler.is_file() or not os.access(compiler, os.X_OK):
                raise ValueError("compiler must be an executable file inside the project root")
        if args.command == "submit":
            emit(queue.submit(args, compiler))
        elif args.command == "status":
            emit(queue.status(args.job) if args.job else [queue.status(job) for job in queue.job_ids()])
        elif args.command == "retry":
            emit(queue.retry(args.job))
        else:
            while True:
                result = queue.work_one(compiler, args.node)
                if result is not None:
                    emit(result)
                if args.once:
                    if result is None:
                        emit({"state": "idle"})
                    return int(bool(result and result["state"] == "failed"))
                if result is None:
                    time.sleep(1.0)
    except (OSError, ValueError) as error:
        print(f"scene cook queue: {error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
