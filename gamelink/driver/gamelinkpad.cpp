/**
 * @file gamelink/driver/gamelinkpad.cpp
 * @brief GameLink pad driver: a UMDF 2 HID minidriver that presents one Bluetooth controller.
 *
 * @details Each pad is a root-enumerated device node (`ROOT\GAMELINKPAD\00NN`) that the GameLink
 * host creates with a Bluetooth compatible ID. HIDClass puts the pad's HID collection directly
 * under that node, so SDL and Steam classify the pad as a Bluetooth controller, which is what makes
 * Steam show its battery level. The node number picks the controller: 0-3 Switch Pro, 4-7
 * DualSense, 8-11 Xbox (`gamelink::pad::kind_of_node`). The host sends the pad's state with feature
 * report 0xA0 and reads rumble back with feature report 0xA1; feature report 0xA2 unplugs the pad.
 * Everything else is the console protocol, handled by the kind's `gamelink::pad::device_t`.
 *
 * The pad's Bluetooth address, which is also its serial number, comes from the REG_BINARY value `GameLinkAddress` in
 * the node's `Device Parameters` key, written by the host before it enables the node, so Steam knows each physical
 * controller by its own address. Without it the pad has its node's default address.
 */
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

// platform includes
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
// The WDK headers depend on this order, so clang-format must not sort them: ntstatus.h supplies the NTSTATUS codes
// windows.h left out, wdf.h needs them, hidport.h needs wdf.h's kernel types, and initguid.h must come right before
// devpkey.h so its property keys are defined here.
// clang-format off
#include <ntstatus.h>
#include <wdf.h>
#include <hidport.h>
#include <initguid.h>
#include <devpkey.h>
// clang-format on

// standard includes
#include <cwchar>
#include <new>
#include <optional>
#include <vector>

// local includes
#include "src/gamelink/pad/pad.h"

namespace {
  /**
   * @brief Per-pad state, stored in the WDF device context.
   */
  struct device_context_t {
    WDFDEVICE device;  ///< The framework device.
    WDFQUEUE read_queue;  ///< Manual queue holding pending IOCTL_HID_READ_REPORT requests.
    WDFTIMER timer;  ///< Periodic report timer.
    SRWLOCK lock;  ///< Guards `pad`.
    gamelink::pad::device_t *pad;  ///< Protocol state; owned, freed in the cleanup callback.
    unsigned slot;  ///< Node number parsed from the instance ID.
    ULONG period_ms;  ///< Report timer period the pad's kind wants.
    HID_DEVICE_ATTRIBUTES attributes;  ///< VID, PID and version reported to HIDClass.
    HID_DESCRIPTOR hid_descriptor;  ///< HID descriptor reported to HIDClass.
  };

  WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(device_context_t, get_context)

  /**
   * @brief RAII exclusive hold on an SRW lock.
   */
  class lock_guard_t {
  public:
    /**
     * @brief Acquire the lock.
     * @param lock The lock.
     */
    explicit lock_guard_t(SRWLOCK &lock):
        lock_ {lock} {
      AcquireSRWLockExclusive(&lock_);
    }

    ~lock_guard_t() {
      ReleaseSRWLockExclusive(&lock_);
    }

    lock_guard_t(const lock_guard_t &) = delete;
    lock_guard_t &operator=(const lock_guard_t &) = delete;

  private:
    SRWLOCK &lock_;
  };

  /**
   * @brief Copy bytes into a request's output buffer and set its information field.
   * @param request The request.
   * @param data Source bytes.
   * @param size Bytes to copy.
   * @return Status for the request.
   */
  NTSTATUS copy_to_request(WDFREQUEST request, const void *data, size_t size) {
    WDFMEMORY memory;
    NTSTATUS status = WdfRequestRetrieveOutputMemory(request, &memory);
    if (!NT_SUCCESS(status)) {
      return status;
    }
    size_t capacity = 0;
    WdfMemoryGetBuffer(memory, &capacity);
    if (capacity < size) {
      return STATUS_INVALID_BUFFER_SIZE;
    }
    status = WdfMemoryCopyFromBuffer(memory, 0, const_cast<void *>(data), size);
    if (NT_SUCCESS(status)) {
      WdfRequestSetInformation(request, size);
    }
    return status;
  }

  /**
   * @brief Report bytes a HID client wrote (write report, set output report or set feature).
   * @details UMDF passes the report ID as the output buffer length and the report in the input buffer.
   * @param request The request.
   * @return The report, report ID first, or nothing on a malformed request.
   */
  std::optional<std::vector<std::uint8_t>> written_report(WDFREQUEST request) {
    WDFMEMORY output;
    WDFMEMORY input;
    size_t report_id = 0;
    size_t size = 0;
    if (!NT_SUCCESS(WdfRequestRetrieveOutputMemory(request, &output))) {
      return std::nullopt;
    }
    WdfMemoryGetBuffer(output, &report_id);
    if (!NT_SUCCESS(WdfRequestRetrieveInputMemory(request, &input))) {
      return std::nullopt;
    }
    const auto *buffer = static_cast<const std::uint8_t *>(WdfMemoryGetBuffer(input, &size));
    if (buffer == nullptr || size == 0) {
      return std::nullopt;
    }
    std::vector<std::uint8_t> report;
    if (buffer[0] != static_cast<std::uint8_t>(report_id)) {
      report.push_back(static_cast<std::uint8_t>(report_id));
    }
    report.insert(report.end(), buffer, buffer + size);
    return report;
  }

  /**
   * @brief Report ID a HID client asks to read (get feature, get input report).
   * @param request The request.
   * @return The report ID, or nothing on a malformed request.
   */
  std::optional<std::uint8_t> requested_report_id(WDFREQUEST request) {
    WDFMEMORY input;
    size_t size = 0;
    if (!NT_SUCCESS(WdfRequestRetrieveInputMemory(request, &input))) {
      return std::nullopt;
    }
    const auto *buffer = static_cast<const std::uint8_t *>(WdfMemoryGetBuffer(input, &size));
    if (buffer == nullptr || size == 0) {
      return std::nullopt;
    }
    return buffer[0];
  }

  /**
   * @brief Hand queued reports to pending read requests.
   * @details Requests are completed outside the lock, because HIDClass may send the next read
   * from inside the completion.
   * @param context The device context.
   */
  void deliver_reports(device_context_t *context) {
    for (;;) {
      WDFREQUEST request = nullptr;
      std::vector<std::uint8_t> report;
      {
        lock_guard_t guard {context->lock};
        if (context->pad == nullptr || context->pad->queued() == 0) {
          return;
        }
        if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(context->read_queue, &request))) {
          return;
        }
        report = *context->pad->next_report();
      }
      WdfRequestComplete(request, copy_to_request(request, report.data(), report.size()));
    }
  }

  /**
   * @brief Answer IOCTL_HID_GET_STRING.
   * @param context The device context.
   * @param request The request.
   * @return Status for the request.
   */
  NTSTATUS get_string(device_context_t *context, WDFREQUEST request) {
    WDFMEMORY input;
    size_t size = 0;
    NTSTATUS status = WdfRequestRetrieveInputMemory(request, &input);
    if (!NT_SUCCESS(status)) {
      return status;
    }
    const auto *buffer = static_cast<const ULONG *>(WdfMemoryGetBuffer(input, &size));
    if (buffer == nullptr || size < sizeof(ULONG)) {
      return STATUS_INVALID_BUFFER_SIZE;
    }
    const ULONG id = *buffer & 0xFFFF;
    std::wstring text;
    switch (id) {
      case HID_STRING_ID_IMANUFACTURER:
        text = context->pad->manufacturer();
        break;
      case HID_STRING_ID_IPRODUCT:
        text = context->pad->product();
        break;
      case HID_STRING_ID_ISERIALNUMBER:
        text = context->pad->serial();
        break;
      default:
        return STATUS_INVALID_PARAMETER;
    }
    return copy_to_request(request, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
  }

  /**
   * @brief Parse the pad slot from the device's instance ID (`ROOT\GAMELINKPAD\000N`).
   * @param device The framework device.
   * @return The slot, 0-15; 0 if the instance ID cannot be read.
   */
  unsigned query_slot(WDFDEVICE device) {
    WDF_DEVICE_PROPERTY_DATA property;
    WDF_DEVICE_PROPERTY_DATA_INIT(&property, &DEVPKEY_Device_InstanceId);
    WDFMEMORY memory = nullptr;
    DEVPROPTYPE type = 0;
    if (!NT_SUCCESS(WdfDeviceAllocAndQueryPropertyEx(device, &property, NonPagedPool, WDF_NO_OBJECT_ATTRIBUTES, &memory, &type))) {
      return 0;
    }
    size_t size = 0;
    const auto *id = static_cast<const wchar_t *>(WdfMemoryGetBuffer(memory, &size));
    unsigned slot = 0;
    if (id != nullptr && type == DEVPROP_TYPE_STRING) {
      if (const wchar_t *last = std::wcsrchr(id, L'\\'); last != nullptr) {
        slot = static_cast<unsigned>(std::wcstoul(last + 1, nullptr, 10)) & 0x0F;
      }
    }
    WdfObjectDelete(memory);
    return slot;
  }

  /**
   * @brief Read the pad's Bluetooth address from the node's device key (`Device Parameters\GameLinkAddress`).
   * @param device The framework device.
   * @return The address, most significant byte first, or nothing if the host wrote none.
   */
  std::optional<gamelink::pad::address_t> query_address(WDFDEVICE device) {
    WDFKEY key = nullptr;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(device, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) {
      return std::nullopt;
    }
    static constexpr wchar_t value_name[] = L"GameLinkAddress";
    UNICODE_STRING name {sizeof(value_name) - sizeof(wchar_t), sizeof(value_name), const_cast<PWSTR>(value_name)};
    gamelink::pad::address_t address {};
    ULONG length = 0;
    ULONG type = 0;
    const NTSTATUS status = WdfRegistryQueryValue(key, &name, static_cast<ULONG>(address.size()), address.data(), &length, &type);
    WdfRegistryClose(key);
    if (!NT_SUCCESS(status) || type != REG_BINARY || length != address.size()) {
      return std::nullopt;
    }
    return address;
  }

  /**
   * @brief Periodic report timer.
   * @param timer The timer.
   */
  void evt_timer(WDFTIMER timer) {
    auto *context = get_context(WdfTimerGetParentObject(timer));
    {
      lock_guard_t guard {context->lock};
      if (context->pad == nullptr) {
        return;
      }
      context->pad->tick();
    }
    deliver_reports(context);
  }

  /**
   * @brief Handle a HID minidriver IOCTL.
   * @param queue The default queue.
   * @param request The request.
   * @param output_length Output buffer length (unused).
   * @param input_length Input buffer length (unused).
   * @param code The IOCTL code.
   */
  void evt_io_device_control(WDFQUEUE queue, WDFREQUEST request, size_t output_length, size_t input_length, ULONG code) {
    UNREFERENCED_PARAMETER(output_length);
    UNREFERENCED_PARAMETER(input_length);
    auto *context = get_context(WdfIoQueueGetDevice(queue));
    NTSTATUS status = STATUS_NOT_IMPLEMENTED;

    switch (code) {
      case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        status = copy_to_request(request, &context->hid_descriptor, context->hid_descriptor.bLength);
        break;
      case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        status = copy_to_request(request, &context->attributes, sizeof(context->attributes));
        break;
      case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        {
          const auto &descriptor = context->pad->report_descriptor();
          status = copy_to_request(request, descriptor.data(), descriptor.size());
          break;
        }
      case IOCTL_HID_READ_REPORT:
        status = WdfRequestForwardToIoQueue(request, context->read_queue);
        if (NT_SUCCESS(status)) {
          deliver_reports(context);
          return;
        }
        break;
      case IOCTL_HID_WRITE_REPORT:
      case IOCTL_UMDF_HID_SET_OUTPUT_REPORT:
        {
          const auto report = written_report(request);
          if (!report) {
            status = STATUS_INVALID_PARAMETER;
            break;
          }
          {
            lock_guard_t guard {context->lock};
            if (context->pad != nullptr) {
              context->pad->handle_output(report->data(), report->size());
            }
          }
          WdfRequestSetInformation(request, report->size());
          status = STATUS_SUCCESS;
          deliver_reports(context);
          break;
        }
      case IOCTL_UMDF_HID_SET_FEATURE:
        {
          const auto report = written_report(request);
          if (report && gamelink::pad::is_unplug(report->data(), report->size())) {
            // Fail the device the way a Bluetooth pad drops out of range: Windows surprise-removes the HID
            // collection, which applications holding it open cannot veto (they can veto a disable).
            WdfRequestSetInformation(request, report->size());
            WdfRequestComplete(request, STATUS_SUCCESS);
            WdfDeviceSetFailed(context->device, WdfDeviceFailedNoRestart);
            return;
          }
          const auto state = report ? gamelink::pad::decode_host_state(report->data(), report->size()) : std::nullopt;
          if (!state) {
            status = STATUS_INVALID_PARAMETER;
            break;
          }
          {
            lock_guard_t guard {context->lock};
            if (context->pad != nullptr) {
              context->pad->set_host_state(*state);
            }
          }
          WdfRequestSetInformation(request, report->size());
          status = STATUS_SUCCESS;
          deliver_reports(context);
          break;
        }
      case IOCTL_UMDF_HID_GET_FEATURE:
        {
          const auto id = requested_report_id(request);
          if (!id) {
            status = STATUS_INVALID_PARAMETER;
            break;
          }
          if (*id != gamelink::pad::feature_feedback) {
            // The console's own feature reports, such as the DualSense's calibration and pairing info.
            std::optional<std::vector<std::uint8_t>> report;
            {
              lock_guard_t guard {context->lock};
              if (context->pad != nullptr) {
                report = context->pad->get_feature(*id);
              }
            }
            status = report ? copy_to_request(request, report->data(), report->size()) : STATUS_INVALID_PARAMETER;
            break;
          }
          gamelink::pad::feedback_t feedback;
          {
            lock_guard_t guard {context->lock};
            if (context->pad != nullptr) {
              feedback = context->pad->feedback();
            }
          }
          const auto report = gamelink::pad::encode_feedback(feedback);
          status = copy_to_request(request, report.data(), report.size());
          break;
        }
      case IOCTL_HID_GET_STRING:
        status = get_string(context, request);
        break;
      default:
        // Idle notification, activate/deactivate, physical descriptors, indexed strings and input
        // report reads are not needed by a virtual pad.
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }
    WdfRequestComplete(request, status);
  }

  /**
   * @brief Start the report timer when the pad powers up.
   * @param device The framework device.
   * @param previous_state The previous power state (unused).
   * @return STATUS_SUCCESS.
   */
  NTSTATUS evt_d0_entry(WDFDEVICE device, WDF_POWER_DEVICE_STATE previous_state) {
    UNREFERENCED_PARAMETER(previous_state);
    WdfTimerStart(get_context(device)->timer, WDF_REL_TIMEOUT_IN_MS(get_context(device)->period_ms));
    return STATUS_SUCCESS;
  }

  /**
   * @brief Stop the report timer when the pad powers down.
   * @param device The framework device.
   * @param target_state The target power state (unused).
   * @return STATUS_SUCCESS.
   */
  NTSTATUS evt_d0_exit(WDFDEVICE device, WDF_POWER_DEVICE_STATE target_state) {
    UNREFERENCED_PARAMETER(target_state);
    WdfTimerStop(get_context(device)->timer, TRUE);
    return STATUS_SUCCESS;
  }

  /**
   * @brief Free the protocol state when the device object goes away.
   * @param object The framework device.
   */
  void evt_device_cleanup(WDFOBJECT object) {
    auto *context = get_context(object);
    gamelink::pad::device_t *pad;
    {
      lock_guard_t guard {context->lock};
      pad = context->pad;
      context->pad = nullptr;
    }
    delete pad;  // Virtual destructor: frees the kind's own state.
  }

  /**
   * @brief Create the framework device for a new pad device node.
   * @param driver The driver (unused).
   * @param device_init Device initialisation data.
   * @return Status of the device creation.
   */
  NTSTATUS evt_device_add(WDFDRIVER driver, PWDFDEVICE_INIT device_init) {
    UNREFERENCED_PARAMETER(driver);

    // A HID minidriver under UMDF is a filter below mshidumdf.
    WdfFdoInitSetFilter(device_init);

    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDeviceD0Entry = evt_d0_entry;
    power.EvtDeviceD0Exit = evt_d0_exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(device_init, &power);

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, device_context_t);
    attributes.EvtCleanupCallback = evt_device_cleanup;

    WDFDEVICE device;
    NTSTATUS status = WdfDeviceCreate(&device_init, &attributes, &device);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    auto *context = get_context(device);
    context->device = device;
    InitializeSRWLock(&context->lock);
    context->slot = query_slot(device);
    context->pad = gamelink::pad::make_device(context->slot, query_address(device)).release();
    if (context->pad == nullptr) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    context->period_ms = context->pad->tick_period_ms();

    context->attributes.Size = sizeof(HID_DEVICE_ATTRIBUTES);
    context->attributes.VendorID = context->pad->vendor_id();
    context->attributes.ProductID = context->pad->product_id();
    context->attributes.VersionNumber = context->pad->version_number();

    context->hid_descriptor.bLength = sizeof(HID_DESCRIPTOR);
    context->hid_descriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
    context->hid_descriptor.bcdHID = 0x0111;
    context->hid_descriptor.bCountry = 0;
    context->hid_descriptor.bNumDescriptors = 1;
    context->hid_descriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
    context->hid_descriptor.DescriptorList[0].wReportLength = static_cast<USHORT>(context->pad->report_descriptor().size());

    WDF_IO_QUEUE_CONFIG queue_config;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue_config, WdfIoQueueDispatchParallel);
    queue_config.EvtIoDeviceControl = evt_io_device_control;
    status = WdfIoQueueCreate(device, &queue_config, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT(&queue_config, WdfIoQueueDispatchManual);
    status = WdfIoQueueCreate(device, &queue_config, WDF_NO_OBJECT_ATTRIBUTES, &context->read_queue);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    WDF_TIMER_CONFIG timer_config;
    WDF_TIMER_CONFIG_INIT_PERIODIC(&timer_config, evt_timer, context->period_ms);
    timer_config.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES timer_attributes;
    WDF_OBJECT_ATTRIBUTES_INIT(&timer_attributes);
    timer_attributes.ParentObject = device;
    return WdfTimerCreate(&timer_config, &timer_attributes, &context->timer);
  }
}  // namespace

/**
 * @brief Driver entry point, called through the UMDF stub.
 * @param driver_object The driver object.
 * @param registry_path The driver's registry path.
 * @return Status of the driver creation.
 */
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT driver_object, PUNICODE_STRING registry_path) {
  WDF_DRIVER_CONFIG config;
  WDF_DRIVER_CONFIG_INIT(&config, evt_device_add);
  return WdfDriverCreate(driver_object, registry_path, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
