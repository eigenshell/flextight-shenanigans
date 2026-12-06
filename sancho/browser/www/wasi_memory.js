// SPDX-License-Identifier: GPL-2.0-or-later
const ERRNO = {
  SUCCESS: 0, BADF: 8, EXIST: 20, INVAL: 28, ISDIR: 31, NOENT: 44, NOSYS: 52,
  NOTDIR: 54, NOTEMPTY: 55, NOTSUP: 58, SPIPE: 70,
};
const FILETYPE = { CHARACTER_DEVICE: 2, DIRECTORY: 3, REGULAR_FILE: 4 };
const OFLAGS = { CREAT: 1, DIRECTORY: 2, EXCL: 4, TRUNC: 8 };
const FDFLAGS_APPEND = 1;
const WHENCE = { SET: 0, CUR: 1, END: 2 };
const EVENTTYPE_CLOCK = 0;
const ALL_RIGHTS = 0xffffffffffffffffn;
const RIGHTS_SEEK_AND_TELL = (1n << 2n) | (1n << 5n);
const PREOPENED_DIRECTORY_FD = 3;
const RANDOM_CHUNK_BYTES = 65536;
const NS_PER_MS = 1000000n;

export class wasi_exit extends Error {
  constructor(exit_code) {
    super(`exited with ${exit_code}`);
    this.exit_code = exit_code;
  }
}

const fill_random = (bytes) => {
  for (let offset = 0; offset < bytes.length; offset += RANDOM_CHUNK_BYTES) {
    crypto.getRandomValues(bytes.subarray(offset, offset + RANDOM_CHUNK_BYTES));
  }
  return bytes;
};

function create_file_system() {
  let next_inode = 1;
  const now_ns = () => BigInt(Date.now()) * NS_PER_MS;
  const make_node = (type, extra) => ({ type, inode: next_inode++, modified_ns: now_ns(), ...extra });
  const make_directory_node = (parent) => {
    const node = make_node(FILETYPE.DIRECTORY, { entries: new Map(), parent });
    node.parent = parent ?? node;
    return node;
  };
  const make_file_node = (bytes = new Uint8Array(0)) => make_node(FILETYPE.REGULAR_FILE, { bytes, size: bytes.length });
  const root = make_directory_node(null);

  const split_path = (path) => path.split("/").filter((part) => part !== "" && part !== ".");

  const walk = (start, parts) => {
    let node = start;
    for (const part of parts) {
      if (node.type !== FILETYPE.DIRECTORY) return { errno: ERRNO.NOTDIR };
      node = part === ".." ? node.parent : node.entries.get(part);
      if (node === undefined) return { errno: ERRNO.NOENT };
    }
    return { node };
  };

  const find = (start, path) => walk(start, split_path(path));

  const find_parent = (start, path) => {
    const parts = split_path(path);
    const name = parts.pop();
    if (name === undefined || name === "..") return { errno: ERRNO.INVAL };
    const { node, errno } = walk(start, parts);
    if (errno !== undefined) return { errno };
    if (node.type !== FILETYPE.DIRECTORY) return { errno: ERRNO.NOTDIR };
    return { directory: node, name };
  };

  const add_device = (path, read) => {
    const { directory, name } = make_directories_for(path);
    directory.entries.set(name, make_node(FILETYPE.CHARACTER_DEVICE, { read, size: 0 }));
  };

  const make_directories_for = (path) => {
    const parts = split_path(path);
    const name = parts.pop();
    let directory = root;
    for (const part of parts) {
      let next = directory.entries.get(part);
      if (next === undefined) {
        next = make_directory_node(directory);
        directory.entries.set(part, next);
      }
      if (next.type !== FILETYPE.DIRECTORY) throw new Error(`wasi: ${part} in ${path} is not a directory`);
      directory = next;
    }
    return { directory, name };
  };

  const host = {
    write_file(path, contents) {
      const bytes = typeof contents === "string" ? new TextEncoder().encode(contents) : new Uint8Array(contents);
      const { directory, name } = make_directories_for(path);
      directory.entries.set(name, make_file_node(bytes.slice()));
    },
    read_file(path) {
      const { node } = find(root, path);
      if (node === undefined || node.type !== FILETYPE.REGULAR_FILE) return null;
      return node.bytes.slice(0, node.size);
    },
    make_directory(path) {
      const { directory, name } = make_directories_for(path);
      if (name !== undefined && !directory.entries.has(name)) directory.entries.set(name, make_directory_node(directory));
    },
    remove(path) {
      const { directory, name, errno } = find_parent(root, path);
      if (errno === undefined) directory.entries.delete(name);
    },
    list(path = "/") {
      const { node } = find(root, path);
      if (node === undefined || node.type !== FILETYPE.DIRECTORY) return null;
      return [...node.entries.keys()].sort();
    },
  };
  add_device("/dev/urandom", (length) => fill_random(new Uint8Array(length)));
  add_device("/dev/null", () => new Uint8Array(0));

  return { root, find, find_parent, make_directory_node, make_file_node, host };
}

export function create_wasi({ args = ["program"], environment = {}, on_output = () => {} } = {}) {
  const file_system = create_file_system();
  const descriptors = new Map();
  const output_decoders = new Map();
  let memory = null;

  const stdio = (name) => ({ node: { type: FILETYPE.CHARACTER_DEVICE, inode: 0, modified_ns: 0n, size: 0 }, name });
  descriptors.set(0, stdio("stdin"));
  descriptors.set(1, stdio("stdout"));
  descriptors.set(2, stdio("stderr"));
  descriptors.set(PREOPENED_DIRECTORY_FD, { node: file_system.root, position: 0 });

  const view = () => new DataView(memory.buffer);
  const bytes_at = (address, length) => new Uint8Array(memory.buffer, address, length);
  const text_at = (address, length) => new TextDecoder().decode(bytes_at(address, length));
  const encoder = new TextEncoder();

  const iovecs = (address, count) => {
    const memory_view = view();
    const buffers = [];
    for (let index = 0; index < count; index++) {
      const base = memory_view.getUint32(address + index * 8, true);
      const length = memory_view.getUint32(address + index * 8 + 4, true);
      buffers.push(bytes_at(base, length));
    }
    return buffers;
  };

  const write_strings = (strings, pointers_address, buffer_address) => {
    const memory_view = view();
    let offset = buffer_address;
    strings.forEach((string, index) => {
      const bytes = encoder.encode(string + "\0");
      memory_view.setUint32(pointers_address + index * 4, offset, true);
      bytes_at(offset, bytes.length).set(bytes);
      offset += bytes.length;
    });
    return ERRNO.SUCCESS;
  };

  const write_sizes = (strings, count_address, size_address) => {
    const memory_view = view();
    memory_view.setUint32(count_address, strings.length, true);
    const size = strings.reduce((total, string) => total + encoder.encode(string).length + 1, 0);
    memory_view.setUint32(size_address, size, true);
    return ERRNO.SUCCESS;
  };

  const environment_strings = Object.entries(environment).map(([name, value]) => `${name}=${value}`);

  const emit_output = (name, bytes) => {
    if (!output_decoders.has(name)) output_decoders.set(name, { decoder: new TextDecoder(), pending: "" });
    const stream = output_decoders.get(name);
    const lines = (stream.pending + stream.decoder.decode(bytes, { stream: true })).split("\n");
    stream.pending = lines.pop();
    for (const line of lines) on_output(name, line);
  };

  const grow_file = (node, size) => {
    if (size > node.bytes.length) {
      const grown = new Uint8Array(Math.max(size, node.bytes.length * 2));
      grown.set(node.bytes.subarray(0, node.size));
      node.bytes = grown;
    }
    if (size > node.size) node.size = size;
  };

  const set_size = (node, size) => {
    if (size > node.size) grow_file(node, size);
    else node.bytes.fill(0, size, node.size);
    node.size = size;
    node.modified_ns = BigInt(Date.now()) * NS_PER_MS;
  };

  const read_at = (node, buffers, position) => {
    let total = 0;
    for (const buffer of buffers) {
      if (node.type === FILETYPE.CHARACTER_DEVICE) {
        const bytes = node.read ? node.read(buffer.length) : new Uint8Array(0);
        buffer.set(bytes);
        total += bytes.length;
        if (bytes.length < buffer.length) break;
        continue;
      }
      const length = Math.max(0, Math.min(buffer.length, node.size - position - total));
      buffer.set(node.bytes.subarray(position + total, position + total + length));
      total += length;
      if (length < buffer.length) break;
    }
    return total;
  };

  const write_at = (descriptor, buffers, position) => {
    const node = descriptor.node;
    let total = 0;
    for (const buffer of buffers) {
      if (descriptor.name !== undefined) emit_output(descriptor.name, buffer.slice());
      else if (node.type === FILETYPE.REGULAR_FILE) {
        grow_file(node, position + total + buffer.length);
        node.bytes.set(buffer, position + total);
      }
      total += buffer.length;
    }
    if (node.type === FILETYPE.REGULAR_FILE) node.modified_ns = BigInt(Date.now()) * NS_PER_MS;
    return total;
  };

  const with_descriptor = (fd, action) => {
    const descriptor = descriptors.get(fd);
    return descriptor === undefined ? ERRNO.BADF : action(descriptor);
  };

  const write_filestat = (node, address) => {
    const memory_view = view();
    memory_view.setBigUint64(address, 0n, true);
    memory_view.setBigUint64(address + 8, BigInt(node.inode), true);
    memory_view.setUint8(address + 16, node.type);
    memory_view.setBigUint64(address + 24, 1n, true);
    memory_view.setBigUint64(address + 32, BigInt(node.size ?? 0), true);
    for (const offset of [40, 48, 56]) memory_view.setBigUint64(address + offset, node.modified_ns, true);
    return ERRNO.SUCCESS;
  };

  const next_free_fd = () => {
    let fd = PREOPENED_DIRECTORY_FD + 1;
    while (descriptors.has(fd)) fd++;
    return fd;
  };

  const start_directory = (fd) => {
    const descriptor = descriptors.get(fd);
    if (descriptor === undefined) return { errno: ERRNO.BADF };
    if (descriptor.node.type !== FILETYPE.DIRECTORY) return { errno: ERRNO.NOTDIR };
    return { directory: descriptor.node };
  };

  const open_path = (fd, path, oflags, fdflags) => {
    const { directory: start, errno: start_errno } = start_directory(fd);
    if (start_errno !== undefined) return { errno: start_errno };
    let { node } = file_system.find(start, path);
    if (node !== undefined && (oflags & OFLAGS.CREAT) && (oflags & OFLAGS.EXCL)) return { errno: ERRNO.EXIST };
    if (node === undefined) {
      if ((oflags & OFLAGS.CREAT) === 0) return { errno: file_system.find(start, path).errno };
      const { directory, name, errno } = file_system.find_parent(start, path);
      if (errno !== undefined) return { errno };
      node = file_system.make_file_node();
      directory.entries.set(name, node);
    }
    if ((oflags & OFLAGS.DIRECTORY) && node.type !== FILETYPE.DIRECTORY) return { errno: ERRNO.NOTDIR };
    if ((oflags & OFLAGS.TRUNC) && node.type === FILETYPE.REGULAR_FILE) set_size(node, 0);
    const opened = next_free_fd();
    descriptors.set(opened, { node, position: 0, is_append: (fdflags & FDFLAGS_APPEND) !== 0 });
    return { fd: opened };
  };

  const remove_path = (fd, path, is_directory) => {
    const { directory: start, errno: start_errno } = start_directory(fd);
    if (start_errno !== undefined) return start_errno;
    const { directory, name, errno } = file_system.find_parent(start, path);
    if (errno !== undefined) return errno;
    const node = directory.entries.get(name);
    if (node === undefined) return ERRNO.NOENT;
    if (is_directory && node.type !== FILETYPE.DIRECTORY) return ERRNO.NOTDIR;
    if (!is_directory && node.type === FILETYPE.DIRECTORY) return ERRNO.ISDIR;
    if (is_directory && node.entries.size > 0) return ERRNO.NOTEMPTY;
    directory.entries.delete(name);
    return ERRNO.SUCCESS;
  };

  const not_supported = () => ERRNO.NOSYS;

  const wasi_snapshot_preview1 = {
    args_get: (pointers, buffer) => write_strings(args, pointers, buffer),
    args_sizes_get: (count, size) => write_sizes(args, count, size),
    environ_get: (pointers, buffer) => write_strings(environment_strings, pointers, buffer),
    environ_sizes_get: (count, size) => write_sizes(environment_strings, count, size),
    clock_res_get: (clock_id, resolution_address) => {
      view().setBigUint64(resolution_address, 1000n, true);
      return ERRNO.SUCCESS;
    },
    clock_time_get: (clock_id, precision, time_address) => {
      const now_ms = clock_id === 0 ? performance.timeOrigin + performance.now() : performance.now();
      view().setBigUint64(time_address, BigInt(Math.round(now_ms * 1000)) * 1000n, true);
      return ERRNO.SUCCESS;
    },
    fd_advise: () => ERRNO.SUCCESS,
    fd_allocate: (fd, offset, length) => with_descriptor(fd, ({ node }) => {
      if (node.type !== FILETYPE.REGULAR_FILE) return ERRNO.INVAL;
      grow_file(node, Number(offset + length));
      return ERRNO.SUCCESS;
    }),
    fd_close: (fd) => with_descriptor(fd, () => {
      descriptors.delete(fd);
      return ERRNO.SUCCESS;
    }),
    fd_datasync: (fd) => with_descriptor(fd, () => ERRNO.SUCCESS),
    fd_sync: (fd) => with_descriptor(fd, () => ERRNO.SUCCESS),
    fd_fdstat_get: (fd, address) => with_descriptor(fd, (descriptor) => {
      const memory_view = view();
      memory_view.setUint8(address, descriptor.node.type);
      memory_view.setUint16(address + 2, descriptor.is_append ? FDFLAGS_APPEND : 0, true);
      const is_terminal = descriptor.name !== undefined;
      memory_view.setBigUint64(address + 8, is_terminal ? ALL_RIGHTS ^ RIGHTS_SEEK_AND_TELL : ALL_RIGHTS, true);
      memory_view.setBigUint64(address + 16, ALL_RIGHTS, true);
      return ERRNO.SUCCESS;
    }),
    fd_fdstat_set_flags: (fd, flags) => with_descriptor(fd, (descriptor) => {
      descriptor.is_append = (flags & FDFLAGS_APPEND) !== 0;
      return ERRNO.SUCCESS;
    }),
    fd_fdstat_set_rights: (fd) => with_descriptor(fd, () => ERRNO.SUCCESS),
    fd_filestat_get: (fd, address) => with_descriptor(fd, ({ node }) => write_filestat(node, address)),
    fd_filestat_set_size: (fd, size) => with_descriptor(fd, ({ node }) => {
      if (node.type !== FILETYPE.REGULAR_FILE) return ERRNO.INVAL;
      set_size(node, Number(size));
      return ERRNO.SUCCESS;
    }),
    fd_filestat_set_times: (fd) => with_descriptor(fd, () => ERRNO.SUCCESS),
    fd_pread: (fd, iovs, count, offset, read_address) => with_descriptor(fd, ({ node }) => {
      if (node.type === FILETYPE.DIRECTORY) return ERRNO.ISDIR;
      view().setUint32(read_address, read_at(node, iovecs(iovs, count), Number(offset)), true);
      return ERRNO.SUCCESS;
    }),
    fd_pwrite: (fd, iovs, count, offset, written_address) => with_descriptor(fd, (descriptor) => {
      if (descriptor.node.type === FILETYPE.DIRECTORY) return ERRNO.ISDIR;
      view().setUint32(written_address, write_at(descriptor, iovecs(iovs, count), Number(offset)), true);
      return ERRNO.SUCCESS;
    }),
    fd_prestat_get: (fd, address) => {
      if (fd !== PREOPENED_DIRECTORY_FD) return ERRNO.BADF;
      view().setUint8(address, 0);
      view().setUint32(address + 4, 1, true);
      return ERRNO.SUCCESS;
    },
    fd_prestat_dir_name: (fd, address, length) => {
      if (fd !== PREOPENED_DIRECTORY_FD) return ERRNO.BADF;
      bytes_at(address, length).set(encoder.encode("/").subarray(0, length));
      return ERRNO.SUCCESS;
    },
    fd_read: (fd, iovs, count, read_address) => with_descriptor(fd, (descriptor) => {
      if (descriptor.node.type === FILETYPE.DIRECTORY) return ERRNO.ISDIR;
      if (descriptor.name !== undefined) {
        view().setUint32(read_address, 0, true);
        return ERRNO.SUCCESS;
      }
      const length = read_at(descriptor.node, iovecs(iovs, count), descriptor.position);
      descriptor.position += length;
      view().setUint32(read_address, length, true);
      return ERRNO.SUCCESS;
    }),
    fd_readdir: (fd, buffer, length, cookie, used_address) => with_descriptor(fd, ({ node }) => {
      if (node.type !== FILETYPE.DIRECTORY) return ERRNO.NOTDIR;
      const entries = [[".", node], ["..", node.parent], ...node.entries];
      const bytes = [];
      for (let index = Number(cookie); index < entries.length; index++) {
        const [name, entry] = entries[index];
        const name_bytes = encoder.encode(name);
        const header = new DataView(new ArrayBuffer(24));
        header.setBigUint64(0, BigInt(index + 1), true);
        header.setBigUint64(8, BigInt(entry.inode), true);
        header.setUint32(16, name_bytes.length, true);
        header.setUint8(20, entry.type);
        bytes.push(...new Uint8Array(header.buffer), ...name_bytes);
        if (bytes.length >= length) break;
      }
      const used = Math.min(bytes.length, length);
      bytes_at(buffer, used).set(bytes.slice(0, used));
      view().setUint32(used_address, used, true);
      return ERRNO.SUCCESS;
    }),
    fd_renumber: (from, to) => with_descriptor(from, (descriptor) => {
      descriptors.set(to, descriptor);
      descriptors.delete(from);
      return ERRNO.SUCCESS;
    }),
    fd_seek: (fd, offset, whence, position_address) => with_descriptor(fd, (descriptor) => {
      if (descriptor.name !== undefined) return ERRNO.SPIPE;
      const base = { [WHENCE.SET]: 0, [WHENCE.CUR]: descriptor.position, [WHENCE.END]: descriptor.node.size ?? 0 }[whence];
      if (base === undefined) return ERRNO.INVAL;
      const position = base + Number(offset);
      if (position < 0) return ERRNO.INVAL;
      descriptor.position = position;
      view().setBigUint64(position_address, BigInt(position), true);
      return ERRNO.SUCCESS;
    }),
    fd_tell: (fd, position_address) => with_descriptor(fd, (descriptor) => {
      if (descriptor.name !== undefined) return ERRNO.SPIPE;
      view().setBigUint64(position_address, BigInt(descriptor.position), true);
      return ERRNO.SUCCESS;
    }),
    fd_write: (fd, iovs, count, written_address) => with_descriptor(fd, (descriptor) => {
      if (descriptor.node.type === FILETYPE.DIRECTORY) return ERRNO.ISDIR;
      if (descriptor.is_append) descriptor.position = descriptor.node.size;
      const length = write_at(descriptor, iovecs(iovs, count), descriptor.position ?? 0);
      if (descriptor.name === undefined) descriptor.position += length;
      view().setUint32(written_address, length, true);
      return ERRNO.SUCCESS;
    }),
    path_create_directory: (fd, path, length) => {
      const { directory: start, errno: start_errno } = start_directory(fd);
      if (start_errno !== undefined) return start_errno;
      const { directory, name, errno } = file_system.find_parent(start, text_at(path, length));
      if (errno !== undefined) return errno;
      if (directory.entries.has(name)) return ERRNO.EXIST;
      directory.entries.set(name, file_system.make_directory_node(directory));
      return ERRNO.SUCCESS;
    },
    path_filestat_get: (fd, flags, path, length, address) => {
      const { directory: start, errno: start_errno } = start_directory(fd);
      if (start_errno !== undefined) return start_errno;
      const { node, errno } = file_system.find(start, text_at(path, length));
      return errno !== undefined ? errno : write_filestat(node, address);
    },
    path_filestat_set_times: () => ERRNO.SUCCESS,
    path_link: () => ERRNO.NOTSUP,
    path_open: (fd, dirflags, path, length, oflags, rights, inheriting, fdflags, fd_address) => {
      const { fd: opened, errno } = open_path(fd, text_at(path, length), oflags, fdflags);
      if (errno !== undefined) return errno;
      view().setUint32(fd_address, opened, true);
      return ERRNO.SUCCESS;
    },
    path_readlink: () => ERRNO.INVAL,
    path_remove_directory: (fd, path, length) => remove_path(fd, text_at(path, length), true),
    path_rename: (from_fd, from_path, from_length, to_fd, to_path, to_length) => {
      const from_start = start_directory(from_fd);
      const to_start = start_directory(to_fd);
      if (from_start.errno !== undefined) return from_start.errno;
      if (to_start.errno !== undefined) return to_start.errno;
      const from = file_system.find_parent(from_start.directory, text_at(from_path, from_length));
      const to = file_system.find_parent(to_start.directory, text_at(to_path, to_length));
      if (from.errno !== undefined) return from.errno;
      if (to.errno !== undefined) return to.errno;
      const node = from.directory.entries.get(from.name);
      if (node === undefined) return ERRNO.NOENT;
      const replaced = to.directory.entries.get(to.name);
      if (replaced !== undefined && replaced.type === FILETYPE.DIRECTORY) {
        if (node.type !== FILETYPE.DIRECTORY) return ERRNO.ISDIR;
        if (replaced.entries.size > 0) return ERRNO.NOTEMPTY;
      }
      from.directory.entries.delete(from.name);
      to.directory.entries.set(to.name, node);
      if (node.type === FILETYPE.DIRECTORY) node.parent = to.directory;
      return ERRNO.SUCCESS;
    },
    path_symlink: () => ERRNO.NOTSUP,
    path_unlink_file: (fd, path, length) => remove_path(fd, text_at(path, length), false),
    poll_oneoff: (subscriptions, events, count, event_count_address) => {
      const memory_view = view();
      for (let index = 0; index < count; index++) {
        const subscription = subscriptions + index * 48;
        const event = events + index * 32;
        memory_view.setBigUint64(event, memory_view.getBigUint64(subscription, true), true);
        memory_view.setUint16(event + 8, memory_view.getUint8(subscription + 8) === EVENTTYPE_CLOCK ? ERRNO.SUCCESS : ERRNO.NOTSUP, true);
        memory_view.setUint8(event + 10, memory_view.getUint8(subscription + 8));
      }
      memory_view.setUint32(event_count_address, count, true);
      return ERRNO.SUCCESS;
    },
    proc_exit: (exit_code) => {
      throw new wasi_exit(exit_code);
    },
    proc_raise: not_supported,
    random_get: (address, length) => {
      fill_random(bytes_at(address, length));
      return ERRNO.SUCCESS;
    },
    sched_yield: () => ERRNO.SUCCESS,
    sock_accept: not_supported,
    sock_recv: not_supported,
    sock_send: not_supported,
    sock_shutdown: not_supported,
  };

  return {
    imports: { wasi_snapshot_preview1 },
    files: file_system.host,
    attach(instance) {
      memory = instance.exports.memory;
    },
    initialize(instance) {
      memory = instance.exports.memory;
      if (instance.exports._initialize) instance.exports._initialize();
    },
    run(instance) {
      memory = instance.exports.memory;
      try {
        instance.exports._start();
        return 0;
      } catch (error) {
        if (error instanceof wasi_exit) return error.exit_code;
        throw error;
      }
    },
  };
}
