"""Tkinter desktop interface for EMC PLC serial IO access."""

from __future__ import annotations

import queue
import threading
import tkinter as tk
from tkinter import messagebox, ttk

from serial.tools import list_ports

from plc_protocol import (
    ANALOG_MAX_14BIT,
    CHANNEL_COUNT,
    PlcProtocolError,
    PlcSerialClient,
    bits_to_list,
    list_to_bits,
)


class PlcDesktopApp(tk.Tk):
    def __init__(self) -> None:
        super().__init__()
        self.title("EMC PLC Desktop Interface")
        self.geometry("780x620")
        self.minsize(720, 560)

        self.client: PlcSerialClient | None = None
        self.worker_queue: queue.Queue[tuple[str, object]] = queue.Queue()
        self.di_vars = [tk.BooleanVar(value=False) for _ in range(CHANNEL_COUNT)]
        self.do_vars = [tk.BooleanVar(value=False) for _ in range(CHANNEL_COUNT)]
        self.ai_vars = [tk.StringVar(value="-") for _ in range(CHANNEL_COUNT)]
        self.ao_vars = [tk.StringVar(value="0") for _ in range(CHANNEL_COUNT)]

        self.port_var = tk.StringVar()
        self.baud_var = tk.StringVar(value="115200")
        self.address_var = tk.IntVar(value=1)
        self.status_var = tk.StringVar(value="Disconnected")

        self._build_ui()
        self.refresh_ports()
        self.after(100, self._poll_worker_queue)

    def _build_ui(self) -> None:
        root = ttk.Frame(self, padding=12)
        root.pack(fill=tk.BOTH, expand=True)

        connection = ttk.LabelFrame(root, text="Connection", padding=10)
        connection.pack(fill=tk.X)

        ttk.Label(connection, text="Port").grid(row=0, column=0, sticky=tk.W)
        self.port_combo = ttk.Combobox(connection, textvariable=self.port_var, width=28)
        self.port_combo.grid(row=0, column=1, padx=(6, 12), sticky=tk.W)
        ttk.Button(connection, text="Refresh", command=self.refresh_ports).grid(row=0, column=2)

        ttk.Label(connection, text="Baud").grid(row=0, column=3, padx=(18, 0), sticky=tk.W)
        ttk.Entry(connection, textvariable=self.baud_var, width=10).grid(
            row=0, column=4, padx=(6, 12), sticky=tk.W
        )

        ttk.Label(connection, text="Address").grid(row=0, column=5, sticky=tk.W)
        ttk.Spinbox(connection, from_=1, to=255, textvariable=self.address_var, width=5).grid(
            row=0, column=6, padx=(6, 12), sticky=tk.W
        )

        self.connect_button = ttk.Button(connection, text="Connect", command=self.toggle_connection)
        self.connect_button.grid(row=0, column=7, sticky=tk.E)
        connection.columnconfigure(8, weight=1)

        ttk.Label(connection, textvariable=self.status_var).grid(
            row=1, column=0, columnspan=9, pady=(8, 0), sticky=tk.W
        )

        actions = ttk.Frame(root)
        actions.pack(fill=tk.X, pady=(12, 0))
        ttk.Button(actions, text="Get Info", command=self.get_info).pack(side=tk.LEFT)
        ttk.Button(actions, text="Read DI", command=self.read_di).pack(side=tk.LEFT, padx=(8, 0))
        ttk.Button(actions, text="Read AI", command=self.read_ai).pack(side=tk.LEFT, padx=(8, 0))
        ttk.Button(actions, text="Write DO", command=self.write_do).pack(side=tk.LEFT, padx=(8, 0))
        ttk.Button(actions, text="Write AO", command=self.write_ao).pack(side=tk.LEFT, padx=(8, 0))

        body = ttk.Frame(root)
        body.pack(fill=tk.BOTH, expand=True, pady=(12, 0))
        body.columnconfigure(0, weight=1)
        body.columnconfigure(1, weight=1)
        body.rowconfigure(1, weight=1)

        self.info_text = tk.Text(body, height=9, wrap=tk.WORD)
        self.info_text.grid(row=0, column=0, columnspan=2, sticky=tk.NSEW)
        self.info_text.configure(state=tk.DISABLED)

        digital = ttk.LabelFrame(body, text="Digital IO", padding=10)
        digital.grid(row=1, column=0, padx=(0, 6), pady=(12, 0), sticky=tk.NSEW)

        ttk.Label(digital, text="DI").grid(row=0, column=0, sticky=tk.W)
        ttk.Label(digital, text="DO").grid(row=0, column=1, sticky=tk.W)
        for channel in range(CHANNEL_COUNT):
            ttk.Checkbutton(
                digital,
                text=f"DI {channel}",
                variable=self.di_vars[channel],
                state=tk.DISABLED,
            ).grid(row=channel + 1, column=0, sticky=tk.W, pady=2)
            ttk.Checkbutton(
                digital,
                text=f"DO {channel}",
                variable=self.do_vars[channel],
            ).grid(row=channel + 1, column=1, sticky=tk.W, padx=(20, 0), pady=2)

        analog = ttk.LabelFrame(body, text="Analog IO", padding=10)
        analog.grid(row=1, column=1, padx=(6, 0), pady=(12, 0), sticky=tk.NSEW)

        ttk.Label(analog, text="AI").grid(row=0, column=0, sticky=tk.W)
        ttk.Label(analog, text="AO").grid(row=0, column=1, sticky=tk.W, padx=(20, 0))
        for channel in range(CHANNEL_COUNT):
            ttk.Label(analog, text=f"AI {channel}:").grid(row=channel + 1, column=0, sticky=tk.W)
            ttk.Label(analog, textvariable=self.ai_vars[channel], width=8).grid(
                row=channel + 1, column=0, sticky=tk.E, padx=(52, 0), pady=2
            )
            ttk.Label(analog, text=f"AO {channel}:").grid(
                row=channel + 1, column=1, sticky=tk.W, padx=(20, 0)
            )
            ttk.Spinbox(
                analog,
                from_=0,
                to=ANALOG_MAX_14BIT,
                textvariable=self.ao_vars[channel],
                width=8,
            ).grid(row=channel + 1, column=1, sticky=tk.E, padx=(76, 0), pady=2)

        log_frame = ttk.LabelFrame(root, text="Log", padding=8)
        log_frame.pack(fill=tk.BOTH, expand=True, pady=(12, 0))
        self.log_text = tk.Text(log_frame, height=7, wrap=tk.WORD)
        self.log_text.pack(fill=tk.BOTH, expand=True)
        self.log_text.configure(state=tk.DISABLED)

    def refresh_ports(self) -> None:
        ports = [port.device for port in list_ports.comports()]
        self.port_combo["values"] = ports
        if ports and not self.port_var.get():
            self.port_var.set(ports[0])
        self._log(f"Found ports: {', '.join(ports) if ports else 'none'}")

    def toggle_connection(self) -> None:
        if self.client is not None:
            self.client.close()
            self.client = None
            self.connect_button.configure(text="Connect")
            self.status_var.set("Disconnected")
            self._log("Disconnected")
            return

        port = self.port_var.get().strip()
        if not port:
            messagebox.showerror("Connection", "Select a serial port first.")
            return

        try:
            baudrate = int(self.baud_var.get())
            self.client = PlcSerialClient(port=port, baudrate=baudrate)
        except Exception as exc:
            self.client = None
            messagebox.showerror("Connection", str(exc))
            return

        self.connect_button.configure(text="Disconnect")
        self.status_var.set(f"Connected to {port} at {baudrate} baud")
        self._log(f"Connected to {port} at {baudrate} baud")

    def get_info(self) -> None:
        self._run_exchange("get-info", lambda client, address: client.get_identity(address))

    def read_di(self) -> None:
        self._run_exchange("read-di", lambda client, address: client.read_di(address))

    def write_do(self) -> None:
        bits = list_to_bits(var.get() for var in self.do_vars)
        self._run_exchange("write-do", lambda client, address: client.write_do(address, bits))

    def read_ai(self) -> None:
        self._run_exchange("read-ai", lambda client, address: client.read_ai(address))

    def write_ao(self) -> None:
        try:
            values = [max(0, min(ANALOG_MAX_14BIT, int(var.get()))) for var in self.ao_vars]
        except ValueError:
            messagebox.showerror("Analog Output", "AO values must be integers.")
            return
        self._run_exchange("write-ao", lambda client, address: client.write_ao(address, values))

    def _run_exchange(self, name: str, action) -> None:
        if self.client is None:
            messagebox.showerror("Connection", "Connect to a serial port first.")
            return

        address = self.address_var.get()
        client = self.client

        def worker() -> None:
            try:
                result = action(client, address)
                self.worker_queue.put((name, result))
            except Exception as exc:
                self.worker_queue.put(("error", f"{name}: {exc}"))

        threading.Thread(target=worker, daemon=True).start()

    def _poll_worker_queue(self) -> None:
        try:
            while True:
                name, result = self.worker_queue.get_nowait()
                self._handle_worker_result(name, result)
        except queue.Empty:
            pass
        self.after(100, self._poll_worker_queue)

    def _handle_worker_result(self, name: str, result: object) -> None:
        if name == "error":
            self._log(str(result))
            return

        if name == "get-info":
            identity = result
            self._set_info(
                "\n".join(
                    (
                        f"Address: {self.address_var.get()}",
                        f"Card type: {identity.card_type_name}",
                        f"Firmware: {identity.firmware_major}.{identity.firmware_minor}",
                        f"Hardware revision: {identity.hardware_revision}",
                        f"Protocol: {identity.protocol_version}",
                        f"Channels: {identity.channel_count}",
                        f"Capabilities: {identity.capabilities}",
                        f"Input payload: {identity.input_payload_size} bytes",
                        f"Output payload: {identity.output_payload_size} bytes",
                        f"Analog resolution: {identity.analog_resolution_bits} bits",
                    )
                )
            )
            self._log("Read identity")
            return

        if name == "read-di":
            for var, value in zip(self.di_vars, bits_to_list(int(result))):
                var.set(value)
            self._log(f"Read DI: 0x{int(result):02X}")
            return

        if name == "write-do":
            for var, value in zip(self.do_vars, bits_to_list(int(result))):
                var.set(value)
            self._log(f"Wrote DO: 0x{int(result):02X}")
            return

        if name == "read-ai":
            for var, value in zip(self.ai_vars, result):
                var.set(str(value))
            self._log("Read AI")
            return

        if name == "write-ao":
            for var, value in zip(self.ao_vars, result):
                var.set(str(value))
            self._log("Wrote AO")

    def _set_info(self, text: str) -> None:
        self.info_text.configure(state=tk.NORMAL)
        self.info_text.delete("1.0", tk.END)
        self.info_text.insert(tk.END, text)
        self.info_text.configure(state=tk.DISABLED)

    def _log(self, text: str) -> None:
        self.log_text.configure(state=tk.NORMAL)
        self.log_text.insert(tk.END, text + "\n")
        self.log_text.see(tk.END)
        self.log_text.configure(state=tk.DISABLED)


def main() -> None:
    try:
        PlcDesktopApp().mainloop()
    except PlcProtocolError as exc:
        messagebox.showerror("PLC Protocol", str(exc))


if __name__ == "__main__":
    main()
