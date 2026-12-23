#include <Transmitter.hpp>
#include <unistd.h>
#include <mavsdk/log_callback.h>

namespace txr
{

Transmitter::Transmitter(const txr::Settings& settings)
	: _settings(settings)
{
	// Disable mavsdk noise
	mavsdk::log::subscribe([](...) {
		// https://mavsdk.mavlink.io/main/en/cpp/guide/logging.html
		return true;
	});
}

bool Transmitter::start()
{
	//// Setup Bluetooth
	_bluetooth = std::make_shared<bt::Bluetooth>(_settings.bluetooth_device);

	if (!_bluetooth->initialize()) {
		return false;
	}

	LOG("Waiting for MAVSDK connection: %s", _settings.mavsdk_connection_url.c_str());

	while (!wait_for_mavsdk_connection(3)) {
		if (_should_exit) {
			return false;
		}
	}

	set_operator_id(_settings.operator_id, _settings.operator_id_type);

	_mavlink->subscribe_message(MAVLINK_MSG_ID_HEARTBEAT, [this](const mavlink_message_t& message) {
		if (message.sysid == 1 && message.compid == 1) {
			// LOG("MAVLINK_MSG_ID_HEARTBEAT: %u / %u", message.sysid, message.compid);
			std::lock_guard<std::mutex> lock(_heartbeat_mutex);
			mavlink_msg_heartbeat_decode(&message, &_heartbeat_msg);
		}
	});

	_mavlink->subscribe_message(MAVLINK_MSG_ID_OPEN_DRONE_ID_LOCATION, [this](const mavlink_message_t& message) {
		// LOG("MAVLINK_MSG_ID_OPEN_DRONE_ID_LOCATION: %u / %u", message.sysid, message.compid);
		std::lock_guard<std::mutex> lock(_location_mutex);
		mavlink_msg_open_drone_id_location_decode(&message, &_location_msg);
	});

	_mavlink->subscribe_message(MAVLINK_MSG_ID_OPEN_DRONE_ID_SYSTEM, [this](const mavlink_message_t& message) {
		// LOG("MAVLINK_MSG_ID_OPEN_DRONE_ID_SYSTEM: %u / %u", message.sysid, message.compid);
		std::lock_guard<std::mutex> lock(_system_mutex);
		mavlink_msg_open_drone_id_system_decode(&message, &_system_msg);
	});

	return true;
}

void Transmitter::stop()
{
	if (_bluetooth.get()) _bluetooth->stop();

	_should_exit.store(true);
}

bool Transmitter::wait_for_mavsdk_connection(double timeout_s)
{
	// Component ID 236: ground stations recognise a Remote ID device by it
	auto config = mavsdk::Mavsdk::Configuration(1, MAV_COMP_ID_ODID_TXRX_1, true);
	_mavsdk = std::make_shared<mavsdk::Mavsdk>(config);

	auto result = _mavsdk->add_any_connection(_settings.mavsdk_connection_url);

	if (result != mavsdk::ConnectionResult::Success) {
		return false;
	}

	auto system = _mavsdk->first_autopilot(timeout_s);

	if (!system) {
		return false;
	}

	LOG("Connected to autopilot");
	_mavlink = std::make_shared<mavsdk::MavlinkPassthrough>(system.value());

	return true;
}


void Transmitter::run_state_machine()
{
	uint64_t loop_rate_ms = 200;

	while (!_should_exit) {

		uint64_t start_time = millis();

		_toggle_legacy = !_toggle_legacy;

		if (_toggle_legacy) {
			_bluetooth->enable_legacy_advertising();

		} else {
			_bluetooth->enable_le_extended_advertising();
		}

		subscribe_new_systems();

		if (millis() - _last_arm_status_ms >= 1000) {
			_last_arm_status_ms = millis();
			send_arm_status();
		}

		// Fill in the data from mavlink messages
		struct ODID_UAS_Data data = {};
		// Operator ID
		{
			std::lock_guard<std::mutex> lock(_operator_mutex);
			data.OperatorID.OperatorIdType = (ODID_operatorIdType_t)_operator_id_type;
			_operator_id.copy(data.OperatorID.OperatorId, ODID_ID_SIZE);
		}
		// Basic ID
		{
			std::lock_guard<std::mutex> lock(_heartbeat_mutex);
			data.BasicID[0].IDType = (ODID_idtype_t)MAV_ODID_ID_TYPE_SERIAL_NUMBER;
			data.BasicID[0].UAType = (ODID_uatype)_heartbeat_msg.type;
			strcpy(data.BasicID[0].UASID, _settings.uas_serial_number.c_str());
		}
		// Location / Vector
		{
			std::lock_guard<std::mutex> lock(_location_mutex);
			data.Location.Status = (ODID_status_t)_location_msg.status;
			data.Location.Direction = float(_location_msg.direction) / 100.f;
			data.Location.SpeedHorizontal = float(_location_msg.speed_horizontal) / 100.f;
			data.Location.SpeedVertical = float(_location_msg.speed_vertical) / 100.f;
			data.Location.Latitude = double(_location_msg.latitude) / 1.e7;
			data.Location.Longitude = double(_location_msg.longitude) / 1.e7;
			data.Location.AltitudeBaro = _location_msg.altitude_barometric;
			data.Location.AltitudeGeo = _location_msg.altitude_geodetic;
			data.Location.HeightType = (ODID_Height_reference)_location_msg.height_reference;
			data.Location.Height = _location_msg.height;
			data.Location.HorizAccuracy = (ODID_Horizontal_accuracy_t)_location_msg.horizontal_accuracy;
			data.Location.VertAccuracy = (ODID_Vertical_accuracy_t)_location_msg.vertical_accuracy;
			data.Location.BaroAccuracy = (ODID_Vertical_accuracy_t)_location_msg.barometer_accuracy;
			data.Location.SpeedAccuracy = (ODID_Speed_accuracy_t)_location_msg.speed_accuracy;
			data.Location.TSAccuracy = (ODID_Timestamp_accuracy_t)_location_msg.timestamp_accuracy;
			data.Location.TimeStamp = _location_msg.timestamp;
		}
		// System
		{
			std::lock_guard<std::mutex> lock(_system_mutex);
			data.System.OperatorLocationType = (ODID_operator_location_type_t)_system_msg.operator_location_type;
			data.System.ClassificationType = (ODID_classification_type_t)_system_msg.classification_type;
			data.System.OperatorLatitude = _system_msg.operator_latitude / 1.e7;
			data.System.OperatorLongitude = _system_msg.operator_longitude / 1.e7;
			data.System.AreaCount = _system_msg.area_count;
			data.System.AreaRadius = _system_msg.area_radius;
			data.System.AreaCeiling = _system_msg.area_ceiling;
			data.System.AreaFloor = _system_msg.area_floor;
			data.System.CategoryEU = (ODID_category_EU_t)_system_msg.category_eu;
			data.System.ClassEU = (ODID_class_EU_t)_system_msg.class_eu;
			data.System.OperatorAltitudeGeo = _system_msg.operator_altitude_geo;
			data.System.Timestamp = _system_msg.timestamp;
		}

		// Send out the data
		send_single_messages(&data);

		// Disable when we're done so that we only broadcast a single advertisement
		if (_toggle_legacy) {
			_bluetooth->disable_legacy_advertising();

		} else {
			_bluetooth->disable_le_extended_advertising();
		}

		// Reschedule loop at fixed rate
		uint64_t elapsed = millis() - start_time;
		uint64_t sleep_time = elapsed > loop_rate_ms ? 0 : loop_rate_ms - elapsed;
		std::this_thread::sleep_for(std::chrono::milliseconds(sleep_time));
	}
}

void Transmitter::send_single_messages(struct ODID_UAS_Data* data)
{
	union ODID_Message_encoded basic_encoded = {};
	union ODID_Message_encoded location_encoded = {};
	union ODID_Message_encoded system_encoded = {};

	if (encodeBasicIDMessage((ODID_BasicID_encoded*) &basic_encoded, &data->BasicID[0])) {
		LOG(RED_TEXT "failed to encode Basic ID" NORMAL_TEXT);
	}

	if (encodeLocationMessage((ODID_Location_encoded*) &location_encoded, &data->Location)) {
		LOG(RED_TEXT "failed to encode Location" NORMAL_TEXT);
	}

	if (encodeSystemMessage((ODID_System_encoded*) &system_encoded, &data->System)) {
		LOG(RED_TEXT "failed to encode System" NORMAL_TEXT);
	}

	union ODID_Message_encoded operator_encoded = {};
	const bool have_operator_id = data->OperatorID.OperatorId[0] != '\0';

	if (have_operator_id && encodeOperatorIDMessage((ODID_OperatorID_encoded*) &operator_encoded, &data->OperatorID)) {
		LOG(RED_TEXT "failed to encode Operator ID" NORMAL_TEXT);
	}

	// We wait 30ms in between message advertisements since the min advertising interval is 20ms
	// This ensures that the data is published, any slower and data will get missed.
	if (_toggle_legacy) {
		// Set BT Legacy advertising data
		_bluetooth->legacy_set_advertising_data(&basic_encoded, ++_basic_msg_counter);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		_bluetooth->legacy_set_advertising_data(&location_encoded, ++_location_msg_counter);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		_bluetooth->legacy_set_advertising_data(&system_encoded, ++_system_msg_counter);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));

		if (have_operator_id) {
			_bluetooth->legacy_set_advertising_data(&operator_encoded, ++_operator_msg_counter);
			std::this_thread::sleep_for(std::chrono::milliseconds(30));
		}

	} else {
		// Send LE Extended advertising data
		_bluetooth->hci_le_set_extended_advertising_data(&basic_encoded, ++_basic_msg_counter);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		_bluetooth->hci_le_set_extended_advertising_data(&location_encoded, ++_location_msg_counter);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		_bluetooth->hci_le_set_extended_advertising_data(&system_encoded, ++_system_msg_counter);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));

		if (have_operator_id) {
			_bluetooth->hci_le_set_extended_advertising_data(&operator_encoded, ++_operator_msg_counter);
			std::this_thread::sleep_for(std::chrono::milliseconds(30));
		}
	}
}

void Transmitter::set_operator_id(const std::string& id, int type)
{
	// EU registration numbers end in "-" and three secret characters which must
	// never be broadcast. Keep only the public part.
	std::string public_id = id.substr(0, id.find('-')).substr(0, ODID_ID_SIZE);

	if (public_id.empty()) {
		return;
	}

	std::lock_guard<std::mutex> lock(_operator_mutex);

	if (public_id != _operator_id) {
		LOG("Operator ID set");
	}

	_operator_id = public_id;
	_operator_id_type = type;
}

void Transmitter::subscribe_new_systems()
{
	for (auto& system : _mavsdk->systems()) {
		const uint8_t sysid = system->get_system_id();

		if (_other_systems.count(sysid)) {
			continue;
		}

		auto passthrough = std::make_shared<mavsdk::MavlinkPassthrough>(system);

		passthrough->subscribe_message(MAVLINK_MSG_ID_OPEN_DRONE_ID_OPERATOR_ID, [this](const mavlink_message_t& message) {
			mavlink_open_drone_id_operator_id_t msg {};
			mavlink_msg_open_drone_id_operator_id_decode(&message, &msg);

			// id_or_mac is only filled for data received from other aircraft
			for (uint8_t byte : msg.id_or_mac) {
				if (byte != 0) {
					return;
				}
			}

			set_operator_id(std::string(msg.operator_id, strnlen(msg.operator_id, sizeof(msg.operator_id))),
					msg.operator_id_type);
		});

		_other_systems[sysid] = passthrough;
	}
}

// QGroundControl sends its Remote ID messages only after it has seen this status
void Transmitter::send_arm_status()
{
	const char* error = "";

	{
		std::lock_guard<std::mutex> lock(_location_mutex);

		if (_location_msg.latitude == 0 && _location_msg.longitude == 0) {
			error = "no position";
		}
	}
	{
		std::lock_guard<std::mutex> lock(_operator_mutex);

		if (_operator_id.empty()) {
			error = "no operator ID";
		}
	}

	const uint8_t status = error[0] ? MAV_ODID_ARM_STATUS_PRE_ARM_FAIL_GENERIC : MAV_ODID_ARM_STATUS_GOOD_TO_ARM;
	char text[MAVLINK_MSG_OPEN_DRONE_ID_ARM_STATUS_FIELD_ERROR_LEN] {};
	strncpy(text, error, sizeof(text) - 1);

	_mavlink->queue_message([&](MavlinkAddress address, uint8_t channel) {
		mavlink_message_t message;
		mavlink_msg_open_drone_id_arm_status_pack_chan(address.system_id, address.component_id, channel,
				&message, status, text);
		return message;
	});
}

} // end namespace txr
