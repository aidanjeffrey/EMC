"""Tkinter desktop interface for EMC PLC serial IO access."""

from __future__ import annotations

import queue
import threading
import tkinter as tk
from tkinter import messagebox, ttk

from serial.tools import list_ports

try:
    from plc_protocol import (
        ANALOG_MAX_14BIT,
        CHANNEL_COUNT,
        PlcProtocolError,
        PlcSerialClient,
        bits_to_list,
        list_to_bits,
    )
    from plc_program import PlcProgramError, compile_program, sample_program
except ModuleNotFoundError:  # pragma: no cover - package-style import fallback
    from .plc_protocol import (
        ANALOG_MAX_14BIT,
        CHANNEL_COUNT,
        PlcProtocolError,
        PlcSerialClient,
        bits_to_list,
        list_to_bits,
    )
    from .plc_program import PlcProgramError, compile_program, sample_program


class PlcDesktopApp(tk.Tk):
    def __init__(self) -> None:
        super().__init__()
        self.title("EMC PLC Desktop Interface")
        self.geometry("780x620")
        self.minsize(720, 560)

        self.client: PlcSerialClient | None = None
        self.worker_queue: queue.Queue[tuple[str, object]] = queue.Queue()
        self.program_runner_thread: threading.Thread | None = None
        self.program_stop_event = threading.Event()
        self.program_running = False
        self.compiled_program = None
        self.di_vars = [tk.BooleanVar(value=False) for _ in range(CHANNEL_COUNT)]
        self.do_vars = [tk.BooleanVar(value=False) for _ in range(CHANNEL_COUNT)]
        self.ai_vars = [tk.StringVar(value="-") for _ in range(CHANNEL_COUNT)]
        self.ao_vars = [tk.StringVar(value="0") for _ in range(CHANNEL_COUNT)]

        self.port_var = tk.StringVar()
        self.baud_var = tk.StringVar(value="115200")
        self.address_var = tk.IntVar(value=0)
        self.status_var = tk.StringVar(value="Disconnected")
        self.program_status_var = tk.StringVar(value="Program idle")
        self.scan_time_var = tk.StringVar(value="100")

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
        ttk.Spinbox(connection, from_=0, to=255, textvariable=self.address_var, width=5).grid(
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

        body = ttk.Notebook(root)
        body.pack(fill=tk.BOTH, expand=True, pady=(12, 0))

        monitor_tab = ttk.Frame(body, padding=4)
        program_tab = ttk.Frame(body, padding=4)
        body.add(monitor_tab, text="Monitor")
        body.add(program_tab, text="Program")

        monitor_tab.columnconfigure(0, weight=1)
        monitor_tab.columnconfigure(1, weight=1)
        monitor_tab.rowconfigure(1, weight=1)

        self.info_text = tk.Text(monitor_tab, height=9, wrap=tk.WORD)
        self.info_text.grid(row=0, column=0, columnspan=2, sticky=tk.NSEW)
        self.info_text.configure(state=tk.DISABLED)

        digital = ttk.LabelFrame(monitor_tab, text="Digital IO", padding=10)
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

        analog = ttk.LabelFrame(monitor_tab, text="Analog IO", padding=10)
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

        self._build_program_tab(program_tab)

        log_frame = ttk.LabelFrame(root, text="Log", padding=8)
        log_frame.pack(fill=tk.BOTH, expand=True, pady=(12, 0))
        self.log_text = tk.Text(log_frame, height=7, wrap=tk.WORD)
        self.log_text.pack(fill=tk.BOTH, expand=True)
        self.log_text.configure(state=tk.DISABLED)

    def _build_program_tab(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(1, weight=1)

        toolbar = ttk.Frame(parent)
        toolbar.grid(row=0, column=0, sticky=tk.EW, pady=(0, 8))

        ttk.Button(toolbar, text="Load Sample", command=self.load_sample_program).pack(side=tk.LEFT)
        ttk.Button(toolbar, text="Validate", command=self.validate_program).pack(
            side=tk.LEFT, padx=(8, 0)
        )
        self.start_program_button = ttk.Button(
            toolbar, text="Start", command=self.start_program_loop
        )
        self.start_program_button.pack(side=tk.LEFT, padx=(8, 0))
        self.stop_program_button = ttk.Button(
            toolbar, text="Stop", command=self.stop_program_loop, state=tk.DISABLED
        )
        self.stop_program_button.pack(side=tk.LEFT, padx=(8, 0))

        ttk.Label(toolbar, text="Scan ms").pack(side=tk.LEFT, padx=(18, 0))
        ttk.Entry(toolbar, textvariable=self.scan_time_var, width=8).pack(side=tk.LEFT, padx=(6, 0))
        ttk.Label(toolbar, textvariable=self.program_status_var).pack(side=tk.RIGHT)

        editor_frame = ttk.LabelFrame(parent, text="Text Program", padding=8)
        editor_frame.grid(row=1, column=0, sticky=tk.NSEW)
        editor_frame.columnconfigure(0, weight=1)
        editor_frame.rowconfigure(0, weight=1)

        self.program_text = tk.Text(editor_frame, wrap=tk.NONE, undo=True, height=18)
        self.program_text.grid(row=0, column=0, sticky=tk.NSEW)
        scroll_y = ttk.Scrollbar(editor_frame, orient=tk.VERTICAL, command=self.program_text.yview)
        scroll_y.grid(row=0, column=1, sticky=tk.NS)
        self.program_text.configure(yscrollcommand=scroll_y.set)
        self.program_text.insert(tk.END, sample_program())

        help_text = (
            "Targets: DO0..DO7, AO0..AO7 | Inputs: DI0..DI7, AI0..AI7 | "
            "Operators: and, or, not, +, -, *, /, //, %, comparisons | "
            "Functions: min(), max(), abs(), clamp(value, low, high)"
        )
        ttk.Label(parent, text=help_text, wraplength=720, justify=tk.LEFT).grid(
            row=2, column=0, sticky=tk.W, pady=(8, 0)
        )

    def refresh_ports(self) -> None:
        ports = [port.device for port in list_ports.comports()]
        self.port_combo["values"] = ports
        if ports and not self.port_var.get():
            self.port_var.set(ports[0])
        self._log(f"Found ports: {', '.join(ports) if ports else 'none'}")

    def toggle_connection(self) -> None:
        if self.client is not None:
            self.stop_program_loop()
            if self.program_runner_thread is not None:
                self.program_runner_thread.join(timeout=2.0)
                self.program_runner_thread = None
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

    def load_sample_program(self) -> None:
        self.program_text.delete("1.0", tk.END)
        self.program_text.insert(tk.END, sample_program())
        self.program_status_var.set("Sample program loaded")

    def validate_program(self) -> bool:
        try:
            self.compiled_program = compile_program(self.program_text.get("1.0", tk.END))
        except PlcProgramError as exc:
            self.compiled_program = None
            self.program_status_var.set("Program invalid")
            messagebox.showerror("Program Validation", str(exc))
            return False

        self.program_status_var.set(
            f"Program valid: {len(self.compiled_program.assignments)} assignment(s)"
        )
        self._log("Validated text program")
        return True

    def start_program_loop(self) -> None:
        if self.client is None:
            messagebox.showerror("Connection", "Connect to a serial port first.")
            return

        if self.program_running:
            return

        if not self.validate_program():
            return

        try:
            scan_ms = max(10, int(self.scan_time_var.get()))
        except ValueError:
            messagebox.showerror("Program", "Scan time must be an integer number of milliseconds.")
            return

        self.program_stop_event.clear()
        self.program_running = True
        self.start_program_button.configure(state=tk.DISABLED)
        self.stop_program_button.configure(state=tk.NORMAL)
        self.program_status_var.set(f"Program running ({scan_ms} ms scan)")

        def worker() -> None:
            while not self.program_stop_event.is_set():
                try:
                    assert self.client is not None
                    assert self.compiled_program is not None
                    address = self.address_var.get()
                    di_bits = self.client.read_di(address)
                    ai_values = self.client.read_ai(address)
                    outputs = self.compiled_program.execute(
                        {
                            "DI": bits_to_list(di_bits),
                            "DO": [var.get() for var in self.do_vars],
                            "AI": ai_values,
                            "AO": [int(var.get()) for var in self.ao_vars],
                        }
                    )
                    do_bits = list_to_bits(bool(value) for value in outputs["DO"])
                    written_do = self.client.write_do(address, do_bits)
                    written_ao = self.client.write_ao(address, outputs["AO"])
                    self.worker_queue.put(
                        (
                            "program-cycle",
                            {
                                "di_bits": di_bits,
                                "ai_values": ai_values,
                                "do_bits": written_do,
                                "ao_values": written_ao,
                            },
                        )
                    )
                except Exception as exc:
                    self.worker_queue.put(("program-error", str(exc)))
                    break

                if self.program_stop_event.wait(scan_ms / 1000.0):
                    break

            self.worker_queue.put(("program-stopped", None))

        self.program_runner_thread = threading.Thread(target=worker, daemon=True)
        self.program_runner_thread.start()

    def stop_program_loop(self) -> None:
        if not self.program_running:
            return
        self.program_stop_event.set()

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

        if name == "program-error":
            self._log(f"Program error: {result}")
            self.program_status_var.set("Program faulted")
            self.stop_program_loop()
            return

        if name == "program-stopped":
            self.program_running = False
            self.start_program_button.configure(state=tk.NORMAL)
            self.stop_program_button.configure(state=tk.DISABLED)
            if self.program_status_var.get() != "Program faulted":
                self.program_status_var.set("Program idle")
            self._log("Program loop stopped")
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
            return

        if name == "program-cycle":
            payload = result
            for var, value in zip(self.di_vars, bits_to_list(int(payload["di_bits"]))):
                var.set(value)
            for var, value in zip(self.ai_vars, payload["ai_values"]):
                var.set(str(value))
            for var, value in zip(self.do_vars, bits_to_list(int(payload["do_bits"]))):
                var.set(value)
            for var, value in zip(self.ao_vars, payload["ao_values"]):
                var.set(str(value))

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
