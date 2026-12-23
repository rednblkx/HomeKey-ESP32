import { type CertificatesStatus, type CertificateType, type MqttConfig, type MiscConfig, type ApiResponse, type ActionsConfig, type ApiError, type ApiSuccess, type CaptivePortalConfig, type WiFiNetwork, CertTypeString } from '../types/api';
import { notifications } from '../stores/notifications.svelte.js';

export async function rebootDevice() {
  try {
    const response = await fetch(`/reboot_device`, {
      method: 'POST'
    });

    if (!response.ok) {
      // the reboot endpoint always sends success=true and message
      // we don't have an API error message to show
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function resetPairings() {
  try {
    const response = await fetch(`/reset_hk_pair`, {
      method: 'POST'
    });

    if (!response.ok) {
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function resetWifi() {
  try {
    const response = await fetch("/reset_wifi_cred", {
      method: 'POST'
    });

    if (!response.ok) {
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function startConfigAP() {
  try {
    const response = await fetch("/start_config_ap", {
      method: 'POST'
    });

    if (!response.ok) {
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function saveConfig<T = MqttConfig | MiscConfig | ActionsConfig>(type: string, data: Partial<T>): Promise<ApiResponse<T>> {
  try {
    const response = await fetch(`/config/save?type=${type}`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
      },
      body: JSON.stringify(data),
    });

    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to save ${type} config: ${errorData.error}`);
      return errorData;
    }

    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to save ${type} config: ${message}`);
    return { success: false, error: message };
  }
}

// Certificate management endpoints
export async function uploadCertificate(type: CertificateType, content: string | ArrayBuffer): Promise<ApiResponse<undefined>> {
  try {
    const response = await fetch(`/certificates?type=${type}`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/x-pem-file',
      },
      body: content,
    });

    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to upload certificate ${CertTypeString[type]}: ${errorData.error}`);
      return errorData;
    }

    const result: ApiSuccess = await response.json();
    if (result.success) {
      notifications.addSuccess(result.message);
    } else {
      notifications.addError(result.message);
    }
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to upload certificate ${CertTypeString[type]}: ${message}`);
    return { success: false, error: message };
  }
}

export async function getCertificateStatus(): Promise<ApiResponse<CertificatesStatus>> {
  try {
    const response = await fetch(`/certificates`);
    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to get certificate status: ${errorData.error}`);
      return errorData;
    }
    const result: ApiResponse<CertificatesStatus> = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to get certificate status: ${message}`);
    return { success: false, error: message };
  }
}

export async function deleteCertificate(type: CertificateType): Promise<ApiResponse<undefined>> {
  try {
    const response = await fetch(`/certificates?type=${type}`, {
      method: 'DELETE',
    });

    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to delete certificate type '${CertTypeString[type]}': ${errorData.error}`);
      return errorData;
    }

    const result: ApiResponse<undefined> = await response.json();
    if (result.success) {
      notifications.addSuccess(result.message);
    } else {
      notifications.addError(`Failed to delete certificate type '${CertTypeString[type]}': ${result.error || 'Unknown error'}`);
    }
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to delete certificate type '${CertTypeString[type]}': ${message}`);
    return { success: false, error: message };
  }
}

export async function getCaptivePortalConfig(): Promise<ApiResponse<CaptivePortalConfig>> {
  try {
    const response = await fetch(`/captive_portal_config`);

    if (!response.ok) {
      const errorData: ApiError = await response.json();
      return errorData;
    }

    const result: ApiResponse<CaptivePortalConfig> = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    return { success: false, error: message };
  }
}

export async function saveCaptivePortalConfig(config: Partial<CaptivePortalConfig>): Promise<ApiResponse<{"ip_addr": string}>> {
  try {
    const response = await fetch(`/captive_portal_config`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
      },
      body: JSON.stringify(config),
    });

    if (!response.ok) {
      const errorData: ApiError = await response.json();
      return errorData;
    }

    const result: ApiSuccess = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    return { success: false, error: message };
  }
}

export async function scanWiFi(): Promise<ApiResponse<WiFiNetwork[]>> {
  try {
    const response = await fetch(`/wifi_scan`);

    if (!response.ok) {
      const errorData: ApiError = await response.json();
      return errorData;
    }

    const result: ApiResponse<WiFiNetwork[]> = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    return { success: false, error: message };
  }
}
