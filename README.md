# RemoteIDTransmitter

Check out the YouTube video announcement here <br>
[![IMAGE ALT TEXT HERE](https://img.youtube.com/vi/VN_R9-af3zg/0.jpg)](https://www.youtube.com/watch?v=VN_R9-af3zg)

### Introduction
Transmit RemoteID messages via Bluetooth on Linux. The software rapidly toggles between standard (legacy) advertisements and extended (LE) advertisements to meet the requirements of simultaneous broadcast as specified in ASTM3411. The `Basic ID`, `Location/Vector`, `System` and, if an operator ID is known, `Operator ID` messages are sent individually. The data is a combination of config file settings and data received from MAVLink messages (OPEN_DRONE_ID_LOCATION, OPEN_DRONE_ID_SYSTEM and OPEN_DRONE_ID_OPERATOR_ID). The data is encoded into a struct and packed into the bluetooth advertisement data.

You can decode these messages by installing the [Wireshark dissector plugin](https://github.com/opendroneid/wireshark-dissector) and using a supported BLE sniffer such as the [NR52840 Dongle](https://www.nordicsemi.com/Products/Development-hardware/nrf52840-dongle). You can also use a mobile app like [Drone Scanner](https://play.google.com/store/apps/details?id=cz.dronetag.dronescanner&hl=en_US) to validate the data being broadcast.

If you are new to RemoteID you will need to familiarize yourself with ASTM3411 and ASTM3586. This software does not guarantee compliance. Testing and validation is the responsibility of the airframe manufacturer. If you have any issues or questions please do not hesitate to ask.

---
### Running the application
Install dependencies
```
sudo apt-get install -y \
	astyle \
	bluez \
	bluez-tools \
	libbluetooth-dev
```
Build
```
make
```
Install
```
make install
```
After installing, you can run the application alongside the PX4 simulator.
1. Edit the config file (`/opt/ark/share/rid-transmitter/config.toml` or `~/.config/ark/rid-transmitter/config.toml` for user override) and change the `connection_url`
	```
	connection_url = "udp://0.0.0.0:14540"
	```
2. Run the application
	```
	rid-transmitter
	```
#### Note
You must be root to use bluetooth. You can give the binary capabilities to use bluetooth.
```
sudo setcap 'cap_net_raw,cap_net_admin+eip' build/rid-transmitter
```

---

### Operator ID
Set `operator_id` (and optionally `operator_id_type`) in the config file. An `OPEN_DRONE_ID_OPERATOR_ID` message from a ground station replaces the value until the application is restarted. Only the part before a `-` is used, so that the secret characters of an EU registration number are never broadcast.

The application identifies itself as component `MAV_COMP_ID_ODID_TXRX_1` and sends `OPEN_DRONE_ID_ARM_STATUS` once per second, because ground stations such as QGroundControl send their Remote ID messages only after receiving it. The status is `PRE_ARM_FAIL_GENERIC` while there is no position or no operator ID. Depending on the `COM_ARM_ODID` setting of PX4 this can affect arming.

### Tested hardware
- [Advantech AIW-170BQ-001](https://buy.advantech.com/AIW-170BQ-001-AIW-170BQ-001/AIW-170BQ-001/model-AIW-170BQ-001.htm)
- [Intel AX210](https://www.intel.com/content/www/us/en/products/sku/204836/intel-wifi-6e-ax210-gig/specifications.html)
- [NXP IW612](https://www.nxp.com/products/wireless-connectivity/wi-fi-plus-bluetooth-plus-802-15-4/2-4-5-ghz-dual-band-1x1-wi-fi-6-802-11ax-plus-bluetooth-5-4-plus-802-15-4-tri-radio-solution:IW612)

### Notes

- We do not use message packs and instead send messages individually due to limitations with advertisement data packet size that varies between hardware.

- BlueZ cannot simultaneously broadcast standard and extended advertisement, so we rapidly toggle between both modes.

- The minimum bluetooth advertising interval is 20ms, so we space advertisements 30ms apart.

- We rely on the mavlink data to contain accurate information. We always transmit the RemoteID data and do not check the accurary of the data before transmitting.

- If things aren't working use `sudo btmon` to help debug.

- Check if your device shows up as an hci device using `hciconfig`.
