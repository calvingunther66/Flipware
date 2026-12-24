import time

from flipper.storage import FlipperStorage
from flipper.utils.cdc import resolve_port


def connect_flipper(
    logger, portname: str = "auto", retry_count: int = 1
) -> FlipperStorage | None:
    port = None
    for i in range(retry_count):
        time.sleep(1)
        logger.info(f"Attempting to find flipper (Attempt {i + 1}/{retry_count}).")

        if port := resolve_port(logger, portname):
            logger.info(f"Found flipper at {port}")
            break

    if not port:
        logger.info("Failed to find flipper")
        return None

    flipper = FlipperStorage(port)
    for i in range(retry_count):
        try:
            flipper.start()
            logger.info("Flipper successfully started.")
            return flipper
        except OSError as e:
            logger.info(f"Failed to start flipper (Attempt {i + 1}/{retry_count}): {e}")
            time.sleep(1)

    logger.error("Flipper failed to start after all retries.")
    return None


def close_running_app(
    storage: FlipperStorage,
    logger,
    max_attempts: int = 10,
    post_close_delay: float = 0.2,
) -> bool:
    logger.info("Closing current app, if any")
    for _ in range(max_attempts):
        storage.send_and_wait_eol("loader close\r")
        result = storage.read.until(storage.CLI_EOL)
        if b"was closed" in result:
            logger.info("App closed")
            storage.read.until(storage.CLI_EOL)
            time.sleep(post_close_delay)
        elif result.startswith(b"No application"):
            storage.read.until(storage.CLI_EOL)
            break
        else:
            logger.error(f"Unexpected response: {result.decode('ascii')}")
            return False
    return True
