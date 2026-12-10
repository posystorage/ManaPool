import { createServer as createSocket } from "node:net";
import { createServer } from "vite";
export async function createTestServer() {
  const reservation = createSocket();
  await new Promise((resolve, reject) => {
    reservation.once("error", reject);
    reservation.listen(0, "127.0.0.1", resolve);
  });
  const port = reservation.address().port;
  await new Promise((resolve) => reservation.close(resolve));
  const server = await createServer({
    server: { host: "127.0.0.1", port, hmr: false },
  });
  await server.listen();
  return server;
}
