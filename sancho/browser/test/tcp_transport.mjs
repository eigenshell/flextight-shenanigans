// SPDX-License-Identifier: GPL-2.0-or-later
import { connect } from "node:net";

export const create_tcp_transport = (host, port) => {
  const opened_sockets = new Set();
  return {
    opened_sockets,
    open(callbacks) {
      const socket = connect({ host, port });
      opened_sockets.add(socket);
      let is_reported_closed = false;
      const report_closed = () => {
        opened_sockets.delete(socket);
        if (is_reported_closed) return;
        is_reported_closed = true;
        callbacks.on_close();
      };
      socket.setNoDelay(true);
      socket.on("data", (bytes) => callbacks.on_data(new Uint8Array(bytes)));
      socket.on("end", () => {
        report_closed();
        socket.destroy();
      });
      socket.on("error", () => report_closed());
      socket.on("close", () => report_closed());
      return {
        write(bytes) {
          if (!socket.destroyed) socket.write(bytes);
        },
        close() {
          is_reported_closed = true;
          opened_sockets.delete(socket);
          socket.destroy();
        },
      };
    },
  };
};
