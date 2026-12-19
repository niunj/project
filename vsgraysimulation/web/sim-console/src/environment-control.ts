// Shared protocol adapter. The application injects its authenticated transport;
// this module does not invent an HTTP endpoint or create another scene clock.
export interface EnvironmentState {
  schema: 'vsgraysim.environment.state'; version: 1;
  scene_id: string; instance_id: string; revision: string; tick: string;
  scene_seconds: number; fixed_step_seconds: number; paused: boolean;
  utc: {year: number; month: number; day: number; hours_utc: number};
  authored: {utc_origin: Record<string, number>; weather: Record<string, unknown>; ocean: Record<string, unknown> | null};
  sampled_weather: {enabled: boolean; state: Record<string, number>; surface: {wetness: number; snow_cover: number}};
}
export interface EnvironmentPatch {
  utc_origin?: Partial<{year: number; month: number; day: number; hours_utc: number; time_scale: number}>;
  weather?: Record<string, unknown>;
  sea_state?: {beaufort_force: number; wind_azimuth_deg: number};
  ocean?: Partial<{wind_speed_mps: number; wind_azimuth_deg: number; wave_height_m: number;
    wave_length_m: number; swell_height_m: number; swell_length_m: number; temperature_k: number;
    sea_fog: Partial<{visibility_m: number; height_m: number}>}>;
}
export interface EnvironmentRequest {
  schema: 'vsgraysim.environment.command'; version: 1; operation: 'read' | 'apply';
  scene_id: string; instance_id: string; request_id: string;
  expected_revision?: string; patch?: EnvironmentPatch;
}
export type EnvironmentReply = {
  schema: 'vsgraysim.environment.reply'; version: 1; request_id: string;
} & ({status: 'ok' | 'applied'; replayed: boolean; state: EnvironmentState} |
     {status: 'rejected' | 'indeterminate'; error: {code: string; message: string}});
export type EnvironmentTransport = (request: EnvironmentRequest) => Promise<EnvironmentReply>;

export function environmentRead(sceneId: string, instanceId: string, requestId: string = crypto.randomUUID()): EnvironmentRequest {
  return {schema: 'vsgraysim.environment.command', version: 1, operation: 'read',
    scene_id: sceneId, instance_id: instanceId, request_id: requestId};
}
export function environmentEdit(state: EnvironmentState, patch: EnvironmentPatch, requestId: string = crypto.randomUUID()): EnvironmentRequest {
  return {...environmentRead(state.scene_id, state.instance_id, requestId), operation: 'apply',
    expected_revision: state.revision, patch: structuredClone(patch)};
}
export async function sendEnvironment(transport: EnvironmentTransport, request: EnvironmentRequest) {
  // Callers retain the SAME request after an uncertain delivery, not a new ID.
  const reply = await transport(request);
  if (reply.schema !== 'vsgraysim.environment.reply' || reply.version !== 1 || reply.request_id !== request.request_id)
    throw new Error('环境协议或请求标识不匹配');
  if (!['ok', 'applied', 'rejected', 'indeterminate'].includes(reply.status))
    throw new Error('未知的环境回报状态');
  if ((reply.status === 'ok' || reply.status === 'applied') &&
      (reply.state.schema !== 'vsgraysim.environment.state' || reply.state.version !== 1 ||
       reply.state.scene_id !== request.scene_id || reply.state.instance_id !== request.instance_id ||
       typeof reply.state.revision !== 'string' || !/^(0|[1-9][0-9]{0,19})$/.test(reply.state.revision) ||
       typeof reply.state.tick !== 'string' || !/^(0|[1-9][0-9]{0,19})$/.test(reply.state.tick)))
    throw new Error('环境回报不属于当前场景实例');
  return reply;
}
