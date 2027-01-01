package com.example.revrelay

import java.util.UUID

object Uuids {
    // Must match firmware/src/config.h
    val RPM_SERVICE: UUID = UUID.fromString("7d6c0001-5a3b-4f1e-9c2d-1b8e4a6f0001")
    val RPM_CHAR: UUID = UUID.fromString("7d6c0002-5a3b-4f1e-9c2d-1b8e4a6f0001")
    /** The gauge sends one-byte commands (track skip) on this notify characteristic. */
    val CMD_CHAR: UUID = UUID.fromString("7d6c0003-5a3b-4f1e-9c2d-1b8e4a6f0001")

    val SPP: UUID = UUID.fromString("00001101-0000-1000-8000-00805f9b34fb")
    val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
}
