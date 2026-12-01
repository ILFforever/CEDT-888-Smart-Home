'use client';

import React, { useEffect, useState } from 'react';
import { useRouter } from 'next/navigation';
import { BatteryMedium, ChevronDown, Cpu, Droplet, Radio, Sun, Thermometer, Wind } from 'lucide-react';
import { deviceLabel, labelForId } from '@/utils/deviceNames';
import type { DevicesStatus, Device } from '@/types/dashboard';
import { relativeTime } from '@/utils/time';
import { batteryLabel, batteryText } from '@/utils/battery';
import { ModalPortal } from '@/components/glass/ModalPortal';
import { useModalTransition } from '@/components/glass/useModalTransition';
import {
  getDeviceStatusClass as getStatusClass,
  getDeviceStatusText as getStatusText,
} from '@/services/devices.service';

interface SystemStatusCardProps {
  devicesStatus: DevicesStatus | null;
  isExpanded?: boolean;
  /* Controlled view for the Devices page, which puts the toggle in its own
     section header (HardwareViewToggle). Leave unset and the panel shows
     its own toggle, as in the home page's dialog. */
  viewMode?: HardwareView;
}

export type HardwareView = 'devices' | 'sensors';
type ViewMode = HardwareView;

export function HardwareViewToggle({ value, onChange }: { value: HardwareView; onChange: (v: HardwareView) => void }) {
  return (
    <div className="g-seg" data-choice aria-label="Show devices or sensors">
      <button type="button" aria-current={value === 'devices' ? 'true' : undefined} onClick={() => onChange('devices')}>
        <Cpu size={15} aria-hidden="true" /> Devices
      </button>
      <button type="button" aria-current={value === 'sensors' ? 'true' : undefined} onClick={() => onChange('sensors')}>
        <Radio size={15} aria-hidden="true" /> Sensors
      </button>
    </div>
  );
}

const SENSOR_TYPES = new Set(['sensor', 'gas_sensor']);
const RING_CIRCUMFERENCE = 56.5;

function isSensor(device: Device) {
  return SENSOR_TYPES.has(device.type);
}

function deviceKind(device: Device) {
  return device.type?.replace(/_/g, ' ') || 'device';
}

function formatTimestamp(timestamp: any): string {
  if (!timestamp) return 'Never';

  try {
    const date = timestamp.seconds
      ? new Date(timestamp.seconds * 1000)
      : timestamp.toDate && typeof timestamp.toDate === 'function'
        ? timestamp.toDate()
        : new Date(timestamp);

    if (Number.isNaN(date.getTime())) return 'Never';
    return relativeTime(date);
  } catch {
    return 'Never';
  }
}

function formatUptime(ms?: number) {
  if (!ms) return 'N/A';
  const hours = Math.floor(ms / 3600000);
  const minutes = Math.floor((ms % 3600000) / 60000);
  return `${hours}h ${minutes}m`;
}

function statusChipClass(online: boolean, lastSeen?: string | null, type?: string) {
  const status = getStatusClass(online, lastSeen || null, type);
  if (status.includes('online') || online) return 'g-chip g-chip--ok';
  if (status.includes('warning')) return 'g-chip g-chip--warn';
  return 'g-chip';
}

function dotClass(device: Device) {
  if (!device.online) return 'g-dot g-dot--off';
  const battery = getBatteryPercent(device);
  if (battery !== undefined && battery <= 20) return 'g-dot g-dot--warn';
  return 'g-dot g-dot--ok';
}

/** Doorbell, hub and door lock run from the wall; they have no battery to report. */
function isMainsPowered(device: Device) {
  return device.type === 'doorbell' || device.type === 'hub' || device.type === 'main_lcd'
    || device.type === 'actuator' || device.device_id?.startsWith('dl_');
}

function getBatteryPercent(device: Device): number | undefined {
  if (isSensor(device) && device.sensor_data) return device.sensor_data.battery_percent;
  return device.battery;
}

function batteryRingClass(battery: number | undefined, online: boolean) {
  if (!online || battery === undefined) return 'g-ring__fill is-idle';
  if (battery <= 10) return 'g-ring__fill is-crit';
  if (battery <= 25) return 'g-ring__fill is-warn';
  return 'g-ring__fill';
}

function BatteryRing({ battery, online, label }: { battery?: number; online: boolean; label: string }) {
  const pct = online && battery !== undefined ? Math.max(0, Math.min(100, battery)) : 0;
  const dash = ((pct / 100) * RING_CIRCUMFERENCE).toFixed(1);

  return (
    <svg className="g-ring" viewBox="0 0 24 24" role="img" aria-label={label}>
      <circle className="g-ring__track" cx="12" cy="12" r="9" />
      <circle
        className={batteryRingClass(battery, online)}
        cx="12"
        cy="12"
        r="9"
        strokeDasharray={`${dash} ${RING_CIRCUMFERENCE}`}
        transform="rotate(-90 12 12)"
      />
    </svg>
  );
}

function DeviceName({ device }: { device: Device }) {
  return (
    <div className="g-row">
      <i className={dotClass(device)} />
      <div>
        <strong style={{ display: 'block', fontWeight: 600 }}>{device.name || deviceKind(device)}</strong>
        <span className="g-dim g-mono" style={{ fontSize: '12px' }}>{device.device_id || 'N/A'}</span>
      </div>
    </div>
  );
}

export function SystemStatusCard({ devicesStatus, isExpanded = false, viewMode: controlledView }: SystemStatusCardProps) {
  const router = useRouter();
  const [viewMode, setViewMode] = useState<ViewMode>('devices');
  const [selectedSensor, setSelectedSensor] = useState<Device | null>(null);
  // Latched so the card keeps its readings through the closing animation.
  const sensorModal = useModalTransition(selectedSensor);
  const shownSensor = sensorModal.value;

  const allDevices = devicesStatus?.devices || [];
  const doorbellDevice = allDevices.find((device) => device.type === 'doorbell');
  const hubDevice = allDevices.find((device) => device.type === 'hub' || device.type === 'main_lcd');

  const sensorDevices = allDevices.filter(isSensor);
  // The expanded panel's Devices tab: every board that is not a room sensor,
  // door locks included, so its count and its table describe the same list.
  const boardDevices = allDevices.filter((device) => !isSensor(device));
  const onlineBoards = boardDevices.filter((device) => device.online).length;
  const onlineSensors = sensorDevices.filter((device) => device.online).length;

  /** The freshest last_seen we hold across every board. */
  const lastHeardFrom = allDevices.length
    ? relativeTime(
        allDevices
          .map((device) => (device.last_seen ? new Date(device.last_seen).getTime() : 0))
          .reduce((a, b) => Math.max(a, b), 0) || null,
      )
    : 'never';

  useEffect(() => {
    if (!selectedSensor) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') setSelectedSensor(null);
    };
    document.addEventListener('keydown', onKeyDown);
    return () => document.removeEventListener('keydown', onKeyDown);
  }, [selectedSensor]);

  const handleDeviceClick = (device: Device) => (event: React.MouseEvent) => {
    event.stopPropagation();
    if (device.type === 'doorbell') router.push('/doorbell');
    if (device.type === 'hub' || device.type === 'main_lcd') router.push('/hub');
  };

  const compactDevices = [doorbellDevice, hubDevice].filter(Boolean) as Device[];

  if (!isExpanded) {
    return (
      <>
        <header>
          <h2>Devices</h2>
          {/* The authoritative count from the backend's summary. The
              nonSensor/sensor subsets below exclude door locks, so they
              sum to 5 of 6 and disagree with the stat strip. */}
          <span className="g-label">{devicesStatus?.summary.online ?? 0} of {devicesStatus?.summary.total ?? 0} online</span>
        </header>

        {compactDevices.length > 0 ? (
          <div className="g-list">
            {compactDevices.map((device) => {
              const battery = getBatteryPercent(device);
              return (
                <div className="g-list__row" key={device.device_id}>
                  <i className={dotClass(device)} />
                  <p>
                    {device.name || deviceKind(device)}
                    <span>{getStatusText(device.online, device.last_seen || null, device.type)} · {formatTimestamp(device.last_seen)}</span>
                  </p>
                  <button className="g-icon-btn" onClick={handleDeviceClick(device)} aria-label={`Open ${device.name || deviceKind(device)}`}>
                    {device.type === 'doorbell' ? <Radio size={15} /> : <Cpu size={15} />}
                  </button>
                  {battery !== undefined && (
                    <div className="g-row" style={{ gridColumn: '2 / 4', marginTop: 'var(--s-1)' }}>
                      <BatteryRing battery={battery} online={device.online} label={batteryLabel(device.name || deviceKind(device), battery, device.online)} />
                      <span className="g-mono g-dim">{batteryText(battery, device.online)}</span>
                    </div>
                  )}
                </div>
              );
            })}
          </div>
        ) : (
          <div className="g-empty">
            <strong>No devices reporting</strong>
            <p>Doorbell and hub status will appear when the backend returns devices.</p>
          </div>
        )}

        {/* "System health · 6 attention" restated the card's own header
             ("0 of 6 online") in a second vocabulary, and a bare 6 labelled
             "attention" reads as a score. Say the one thing the header does
             not: how the room sensors are doing specifically. */}
        <div className="g-tile" style={{ marginTop: 'var(--s-4)' }}>
          <div className="g-row g-row--between">
            <div>
              <p className="g-label">Room sensors</p>
              <p className="g-sub">
                {sensorDevices.length === 0
                  ? 'None paired yet'
                  : onlineSensors === 0
                    ? 'None are reporting right now'
                    : onlineSensors === sensorDevices.length
                      ? 'All reporting'
                      : `${sensorDevices.length - onlineSensors} not reporting`}
              </p>
            </div>
            <div className={`g-metric-sm g-num ${onlineSensors < sensorDevices.length ? 'is-warn' : ''}`}>
              {onlineSensors}
              <small>of {sensorDevices.length}</small>
            </div>
          </div>
        </div>
      </>
    );
  }

  const view: ViewMode = controlledView ?? viewMode;
  const displayDevices = view === 'devices' ? boardDevices : sensorDevices;

  return (
    <div className="g-stack">
      {/* The "No need attention" pill is gone: the tiles below already say
          how many are online, and the table marks each one that is not. */}
      {!controlledView && <HardwareViewToggle value={viewMode} onChange={setViewMode} />}

      <div className="dash-modal-grid">
        <div className="g-tile">
          <p className="g-label">Devices online</p>
          <div className="g-metric-sm g-num">{onlineBoards}<small>of {boardDevices.length}</small></div>
        </div>
        <div className="g-tile">
          <p className="g-label">Sensors online</p>
          <div className="g-metric-sm g-num">{onlineSensors}<small>of {sensorDevices.length}</small></div>
        </div>
        {/* This read `new Date()` — the clock, not a sync. It showed the
            current time whether or not anything had reported, so it said
            "Last sync 19:47" while every board had been silent since March.
            The real answer is the freshest last_seen we hold. */}
        <div className="g-tile">
          <p className="g-label">Last heard from</p>
          <div className="g-metric-word">{lastHeardFrom}</div>
        </div>
      </div>

      {displayDevices.length > 0 ? (
        <div className="g-scroll">
          <table className="g-table" aria-label={view === 'devices' ? 'System devices' : 'System sensors'}>
            <thead>
              <tr>
                <th>{view === 'devices' ? 'Device' : 'Sensor'}</th>
                <th>Type</th>
                <th>Status</th>
                <th>Battery</th>
                <th>Last seen</th>
                <th className="g-num-cell">Action</th>
              </tr>
            </thead>
            <tbody>
              {displayDevices.map((device) => {
                const battery = getBatteryPercent(device);
                const canOpen = device.type === 'doorbell' || device.type === 'hub' || device.type === 'main_lcd';
                return (
                  <tr key={device.device_id}>
                    <td><DeviceName device={device} /></td>
                    <td style={{ textTransform: 'capitalize' }}>{deviceKind(device)}</td>
                    <td>
                      <span className={statusChipClass(device.online, device.last_seen, device.type)}>
                        {getStatusText(device.online, device.last_seen || null, device.type)}
                      </span>
                    </td>
                    <td>
                      {battery === undefined && isMainsPowered(device) ? (
                        <span className="g-dim">Plugged in</span>
                      ) : (
                        <div className="g-row">
                          <BatteryRing
                            battery={battery}
                            online={device.online}
                            label={batteryLabel(device.name || deviceKind(device), battery, device.online)}
                          />
                          <span className={device.online && battery !== undefined ? 'g-num' : 'g-dim'}>
                            {batteryText(battery, device.online)}
                          </span>
                        </div>
                      )}
                    </td>
                    <td>{formatTimestamp(device.last_seen)}</td>
                    <td className="g-num-cell">
                      {view === 'sensors' ? (
                        <button className="g-btn g-btn--ghost" onClick={() => setSelectedSensor(device)}>Details</button>
                      ) : canOpen ? (
                        <button className="g-btn g-btn--ghost" onClick={handleDeviceClick(device)}>Open</button>
                      ) : (
                        <span className="g-dim">-</span>
                      )}
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      ) : (
        <div className="g-empty">
          <strong>No {view === 'devices' ? 'devices' : 'sensors'} found</strong>
          <p>They will appear here after the backend reports enrolled hardware.</p>
        </div>
      )}

      {sensorModal.render && shownSensor && (
        <ModalPortal>
          <div className={sensorModal.className} role="dialog" aria-modal="true" aria-labelledby="sensor-details-title" onClick={() => setSelectedSensor(null)}>
            <div className="g-pane g-modal__card" onClick={(event) => event.stopPropagation()}>
              {/* Resident first: which room, is it reporting, is the air safe, is
                  the room comfortable, does the battery need charging. The
                  board's internals — id, boot count, sample count, the raw gas
                  value — fold away under Technical details. The raw gas value
                  used to lead the readings labelled "991 ppm"; it is an
                  uncalibrated sensor level, and the real CO ppm was missing. */}
              {(() => {
                const sd = shownSensor.sensor_data ?? {};
                const live = shownSensor.online;
                const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : null);
                const co = num(sd.co_ppm);
                const temp = num(sd.temperature);
                const hum = num(sd.humidity);
                const lux = num(sd.light_lux);
                const battery = num(getBatteryPercent(shownSensor));
                const volts = num(sd.battery_voltage);
                const gas = num(sd.gas_level);
                // Same lines as the dashboard's gas card.
                const coState = co === null ? null : co > 150 ? 'danger' : co > 100 ? 'warning' : 'safe';
                /* An offline or missing value says so in words. A dash in the
                   large thin metric face rendered as a bare line beside its unit. */
                const metric = (v: number | null, unit: React.ReactNode, digits = 1) =>
                  live && v !== null ? (
                    <div className="g-metric-sm g-num">{v.toFixed(digits)}<small>{unit}</small></div>
                  ) : (
                    <p className="sensor-detail__none">No reading</p>
                  );
                const batteryTone = battery === null ? '' : battery <= 10 ? 'is-crit' : battery <= 25 ? 'is-warn' : '';

                return (
                  <>
                    <div className="g-modal__head">
                      <div>
                        <h2 id="sensor-details-title">{deviceLabel(shownSensor)}</h2>
                        <p className="sensor-detail__status">
                          <span className={`g-dot g-dot--${live ? 'ok' : 'off'}`} aria-hidden="true" />
                          {live
                            ? `Reporting · updated ${formatTimestamp(shownSensor.last_seen)}`
                            : `Not reporting · last seen ${formatTimestamp(shownSensor.last_seen)}`}
                        </p>
                      </div>
                      <button className="g-icon-btn" onClick={() => setSelectedSensor(null)} aria-label="Close">
                        <svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round">
                          <path d="M18 6 6 18M6 6l12 12" />
                        </svg>
                      </button>
                    </div>

                    <div className="g-stack sensor-detail">
                      {!live && (
                        <div className="g-notice g-notice--wait" role="status">
                          <span>
                            This sensor has stopped reporting, so it shows no readings rather than old ones. They come
                            back when it reconnects through the hub.
                          </span>
                        </div>
                      )}

                      {co !== null && (
                        <div className="g-tile sensor-detail__safety">
                          <div>
                            <p className="g-label"><Wind size={14} aria-hidden="true" /> Carbon monoxide</p>
                            {metric(co, 'ppm', 0)}
                          </div>
                          {live && coState && (
                            <span className={`g-chip ${coState === 'safe' ? 'g-chip--ok' : coState === 'warning' ? 'g-chip--warn' : 'g-chip--crit'}`}>
                              {coState === 'safe' ? 'Safe' : coState === 'warning' ? 'Above normal' : 'Dangerous'}
                            </span>
                          )}
                        </div>
                      )}

                      <div className="sensor-detail__comfort">
                        <div className="g-tile">
                          <p className="g-label"><Thermometer size={14} aria-hidden="true" /> Temperature</p>
                          {metric(temp, <>&deg;C</>)}
                        </div>
                        <div className="g-tile">
                          <p className="g-label"><Droplet size={14} aria-hidden="true" /> Humidity</p>
                          {metric(hum, '%', 0)}
                        </div>
                        <div className="g-tile">
                          <p className="g-label"><Sun size={14} aria-hidden="true" /> Light</p>
                          {metric(lux, 'lux', lux !== null && lux < 10 ? 1 : 0)}
                        </div>
                      </div>

                      {battery !== null && (
                        <div className="g-tile">
                          <div className="g-meter-row">
                            <span className="g-label" style={{ margin: 0 }}><BatteryMedium size={14} aria-hidden="true" /> Battery</span>
                            <b className={live && batteryTone ? batteryTone : undefined}>
                              {live ? `${battery.toFixed(0)}%` : <span className="g-dim" style={{ fontWeight: 400 }}>No reading</span>}
                              {live && volts !== null && <span className="g-dim" style={{ fontWeight: 400 }}> · {volts.toFixed(2)} V</span>}
                            </b>
                          </div>
                          <div className="g-meter">
                            {live && <i className={batteryTone} style={{ width: `${Math.max(0, Math.min(100, battery))}%` }} />}
                          </div>
                        </div>
                      )}

                      <details className="g-alerts__info sensor-detail__tech">
                        <summary>
                          <span className="g-label" style={{ margin: 0 }}>Technical details</span>
                          <ChevronDown size={16} aria-hidden="true" />
                        </summary>
                        <dl className="g-info">
                          <div><dt>Device id</dt><dd>{shownSensor.device_id}</dd></div>
                          <div><dt>Type</dt><dd>{sd.device_type || shownSensor.type || '—'}</dd></div>
                          <div><dt>Reports through</dt><dd>{sd.forwarded_by ? labelForId(sd.forwarded_by) : '—'}</dd></div>
                          <div><dt>Readings averaged</dt><dd>{sd.sample_count != null ? `${sd.sample_count} samples` : '—'}</dd></div>
                          <div><dt>Gas sensor level</dt><dd>{gas !== null ? `${gas.toFixed(0)} (raw)` : '—'}</dd></div>
                          <div><dt>Boot count</dt><dd>{sd.boot_count ?? '—'}</dd></div>
                          <div><dt>Sensor alert flag</dt><dd>{sd.alert == null ? '—' : sd.alert ? 'On' : 'Off'}</dd></div>
                        </dl>
                      </details>
                    </div>
                  </>
                );
              })()}

              <div className="g-modal__foot">
                <button className="g-btn g-btn--primary" onClick={() => setSelectedSensor(null)}>Done</button>
              </div>
            </div>
          </div>
        </ModalPortal>
      )}
    </div>
  );
}
