"""Sample the last ROS 2 clock value against the local system clock."""

import os
import time

import rclpy
from rclpy.qos import QoSProfile, ReliabilityPolicy
from rosgraph_msgs.msg import Clock


def main():
    rclpy.init(args=[])
    node = rclpy.create_node("bt_workbench_clock", enable_rosout=False)
    latest = None

    def observe(message):
        nonlocal latest
        latest = message.clock.sec * 1_000_000 + message.clock.nanosec // 1000

    node.create_subscription(
        Clock,
        os.environ.get("BT_WORKBENCH_CLOCK_TOPIC", "/clock"),
        observe,
        QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT),
    )
    last = 0
    try:
        while rclpy.ok():
            rclpy.spin_once(node, timeout_sec=0.01)
            now = time.time_ns() // 1000
            if latest is not None and (now < last or now - last >= 5000):
                print(f"{now},{latest}", flush=True)
                last = now
    finally:
        node.destroy_node()
        rclpy.try_shutdown()


if __name__ == "__main__":
    main()
