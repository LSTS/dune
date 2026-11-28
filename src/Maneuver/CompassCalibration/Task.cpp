//***************************************************************************
// Copyright 2007-2026 Universidade do Porto - Faculdade de Engenharia      *
// Laboratório de Sistemas e Tecnologia Subaquática (LSTS)                  *
//***************************************************************************
// This file is part of DUNE: Unified Navigation Environment.               *
//                                                                          *
// Commercial Licence Usage                                                 *
// Licencees holding valid commercial DUNE licences may use this file in    *
// accordance with the commercial licence agreement provided with the       *
// Software or, alternatively, in accordance with the terms contained in a  *
// written agreement between you and Faculdade de Engenharia da             *
// Universidade do Porto. For licensing terms, conditions, and further      *
// information contact lsts@fe.up.pt.                                       *
//                                                                          *
// Modified European Union Public Licence - EUPL v.1.1 Usage                *
// Alternatively, this file may be used under the terms of the Modified     *
// EUPL, Version 1.1 only (the "Licence"), appearing in the file LICENCE.md *
// included in the packaging of this file. You may not use this work        *
// except in compliance with the Licence. Unless required by applicable     *
// law or agreed to in writing, software distributed under the Licence is   *
// distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF     *
// ANY KIND, either express or implied. See the Licence for the specific    *
// language governing permissions and limitations at                        *
// https://github.com/LSTS/dune/blob/master/LICENCE.md and                  *
// http://ec.europa.eu/idabc/eupl.html.                                     *
//***************************************************************************
// Author: Pedro Calado                                                     *
//***************************************************************************

// ISO C++ 98 headers.
#include <map>
#include <string>
#include <vector>

// DUNE headers.
#include <DUNE/DUNE.hpp>

namespace Maneuver
{
  namespace CompassCalibration
  {
    using DUNE_NAMESPACES;

    //! Minimum radius admissible for loitering
    static const float c_min_radius = 5.0f;
    //! Minimum admissible amplitude to check yoyoing motion
    static const float c_min_amplitude = 0.5f;
    //! Minimum number of turns for admissible solution.
    static const unsigned c_min_turns = 3;
    //! Time for the depth controller to accept the pitch loop calibration (s).
    static const double c_pitch_accept_time = 5.0;

    //! Phases of the pitch loop calibration.
    enum PitchPhase
    {
      //! Not started.
      PP_NONE,
      //! Leg to start at the next estimated state.
      PP_LEG,
      //! Leg started, calibration requested.
      PP_REQUESTED,
      //! Depth controller calibrating.
      PP_CALIBRATING,
      //! Over.
      PP_DONE
    };

    struct Arguments
    {
      //! Saturation level for variation in pitch references.
      double variation;
      //! AHRS entity labels.
      std::vector<std::string> label_ahrs;
      //! Tolerance in cross-track error to consider loiter has started
      float cross_tol;
      //! Number of 360 degree turns until calibration
      float turns;
      //! Perform compass calibration if true
      bool compass_calib;
      //! Calibrate the pitch loop on a straight leg.
      bool pitch_calib;
      //! Entity label of the depth controller.
      std::string depth_label;
      //! Length of the leg of the pitch loop calibration.
      float leg_length;
    };

    //! Calibration channel of a single AHRS entity.
    struct CalibrationChannel
    {
      //! Compass calibration algorithm.
      DUNE::Navigation::CompassCalibration ccal;
      //! Magnetic Field for Compass Calibration.
      IMC::MagneticField mfield;
      //! AHRS entity label.
      std::string label;
    };

    struct Task: public DUNE::Maneuvers::Maneuver
    {
      //! Desired Path message.
      IMC::DesiredPath m_path;
      //! Desired Pitch for the maneuver.
      IMC::DesiredPitch m_pitch;
      //! EstimatedState.
      IMC::EstimatedState m_estate;
      //! Calibration channels indexed by AHRS entity id.
      std::map<unsigned, CalibrationChannel> m_channels;
      //! Yoyo motion controller.
      DUNE::Control::YoYoMotion* m_yoyo;
      //! Z units for the maneuver.
      IMC::ZUnits m_zunits;
      //! End time of the maneuver.
      double m_end_time;
      //! Duration of the maneuver
      uint16_t m_duration;
      //! In calibrating phase
      bool m_calibrating;
      //! Already calibrated
      bool m_calibrated;
      //! True if a pitch message has been dispatched already
      bool m_dispatched;
      //! Started yoyo movements (not necessarily calibrating)
      bool m_yoyo_ing;
      //! Last value of psi
      float m_last_psi;
      //! Accumulated psi variation
      float m_accum_psi;
      //! Yoyo's amplitude
      float m_amplitude;
      //! Pitch loop calibration: phase, time of the request, entity of the
      //! depth controller and its "calibrating" and "calibrated" states.
      PitchPhase m_pitch_phase;
      double m_pitch_request;
      unsigned m_depth_eid;
      std::string m_state_calibrating;
      std::string m_state_calibrated;
      //! Task arguments.
      Arguments m_args;

      Task(const std::string& name, Tasks::Context& ctx):
        DUNE::Maneuvers::Maneuver(name, ctx),
        m_yoyo(NULL),
        m_calibrating(false),
        m_calibrated(false),
        m_yoyo_ing(false),
        m_pitch_phase(PP_NONE),
        m_pitch_request(0.0),
        m_depth_eid(DUNE_IMC_CONST_UNK_EID)
      {
        param("Maximum Pitch Variation", m_args.variation)
        .defaultValue("10.0")
        .units(Units::Degree)
        .description("Maximum pitch variation step when changing z direction");

        param("Entity Label - Compass", m_args.label_ahrs)
        .defaultValue("AHRS")
        .description("Comma-separated list of entity labels of 'AHRS' messages");

        param("Cross Track Tolerance", m_args.cross_tol)
        .defaultValue("1.0")
        .units(Units::Meter)
        .description("Tolerance in cross-track error to consider loiter has started");

        param("Number Of Turns", m_args.turns)
        .defaultValue("1.0")
        .description("Number of 360 degree turns until calibration");

        param("Calibrate Compass", m_args.compass_calib)
        .defaultValue("true")
        .description("Perform compass calibration if true");

        param("Calibrate Pitch Loop", m_args.pitch_calib)
        .defaultValue("false")
        .description("After the turns (or, without compass calibration, instead of them), "
                     "follow a straight leg at the depth of the maneuver and ask the depth "
                     "controller for a pitch loop calibration");

        param("Depth Controller Entity Label", m_args.depth_label)
        .defaultValue("Depth MPC")
        .description("Entity label of the depth controller that calibrates the pitch loop");

        param("Pitch Loop Leg Length", m_args.leg_length)
        .defaultValue("150.0")
        .minimumValue("50.0")
        .units(Units::Meter)
        .description("Length of the straight leg of the pitch loop calibration: along the "
                     "heading at the end of the turns, or towards the maneuver's location "
                     "without compass calibration");

        m_state_calibrating = DTR(Status::getString(Status::CODE_CALIBRATING));
        m_state_calibrated = DTR(Status::getString(Status::CODE_CALIBRATED));

        bindToManeuver<Task, IMC::CompassCalibration>();
        bind<IMC::EntityState>(this);
        bind<IMC::EstimatedState>(this);
        bind<IMC::EulerAngles>(this);
        bind<IMC::MagneticField>(this);
      }

      void
      onUpdateParameters(void)
      {
        if (paramChanged(m_args.variation))
          m_args.variation = Angles::radians(m_args.variation);

        if (paramChanged(m_args.compass_calib))
        {
          if (!isActive())
            clearCalibration();
        }
      }

      void
      onResourceRelease(void)
      {
        Memory::clear(m_yoyo);
      }

      void
      onEntityResolution(void)
      {
        try
        {
          m_depth_eid = resolveEntity(m_args.depth_label);
        }
        catch (...)
        {
          m_depth_eid = DUNE_IMC_CONST_UNK_EID;
        }

        m_channels.clear();

        for (const std::string& label : m_args.label_ahrs)
        {
          unsigned eid;

          try
          {
            eid = resolveEntity(label);
          }
          catch (...)
          {
            war(DTR("failed to resolve entity '%s'"), label.c_str());
            continue;
          }

          CalibrationChannel& channel = m_channels[eid];
          channel.label = label;
          channel.mfield.setDestinationEntity(eid);
        }
      }

      void
      onManeuverDeactivation(void)
      {
        // Do not calibrate.
        if (!m_args.compass_calib)
          return;

        // Already calibrated.
        if (m_calibrated)
          return;

        // Number of turns.
        unsigned turns = (unsigned)std::floor(std::fabs(m_accum_psi / c_two_pi));

        // Check if we have sufficient data.
        if (!m_calibrating || turns < c_min_turns)
        {
          err(DTR("insufficient data for calibration"));
        }
        else
        {
          calibrate(false);
          for (const auto& itr : m_channels)
          {
            const CalibrationChannel& channel = itr.second;
            err(DTR("%s entity not calibrated. Calibration values with %d turns: %f, %f, 0.0"),
                channel.label.c_str(), turns, channel.mfield.x, channel.mfield.y);
          }
        }
      }

      void
      consume(const IMC::CompassCalibration* maneuver)
      {
        setControl(IMC::CL_PATH);

        if (maneuver->radius < c_min_radius)
        {
          war(DTR("forcing minimum of %.1f"), c_min_radius);
          m_path.lradius = c_min_radius;
        }
        else
        {
          m_path.lradius = maneuver->radius;
        }

        m_path.end_lat = maneuver->lat;
        m_path.end_lon = maneuver->lon;
        m_path.end_z = maneuver->z;
        m_path.end_z_units = maneuver->z_units;

        m_zunits = static_cast<IMC::ZUnits>(maneuver->z_units);

        if (maneuver->direction == IMC::CompassCalibration::LD_CCLOCKW)
          m_path.flags = IMC::DesiredPath::FL_CCLOCKW;
        else
          m_path.flags = 0;  // clockwise by default

        m_path.speed = maneuver->speed;
        m_path.speed_units = maneuver->speed_units;

        m_duration = maneuver->duration;

        m_amplitude = maneuver->amplitude;

        // set but do not send
        m_pitch.value = 0;

        m_end_time = -1;
        m_calibrating = false;
        m_calibrated = false;
        m_yoyo_ing = false;
        m_dispatched = false;
        m_pitch_phase = PP_NONE;

        // Clear compass_calibration data
        clearCalibration();

        if (m_args.compass_calib && m_channels.empty())
          war(DTR("no AHRS entities resolved, compass will not be calibrated"));

        if (m_zunits != IMC::Z_DEPTH && m_zunits != IMC::Z_ALTITUDE)
        {
          signalInvalidZ();
          return;
        }

        // initialize yoyo motion controller
        Memory::clear(m_yoyo);

        m_yoyo = new YoYoMotion(this, maneuver->pitch, maneuver->z,
                                (IMC::ZUnits)maneuver->z_units,
                                maneuver->amplitude, m_args.variation);

        // Pitch loop calibration only: straight to the leg, towards the
        // maneuver's location, from the vehicle's position (known at the
        // next estimated state, as the maneuver was inactive until now).
        if (m_args.pitch_calib && !m_args.compass_calib)
          m_pitch_phase = PP_LEG;
        else
          dispatch(m_path);
      }

      void
      consume(const IMC::EstimatedState* msg)
      {
        if (msg->getSource() != getSystemId())
          return;

        m_estate = *msg;

        if (m_pitch_phase == PP_LEG)
        {
          startPitchLeg(true);
          return;
        }

        if (m_pitch_phase == PP_REQUESTED && Clock::get() - m_pitch_request > c_pitch_accept_time)
        {
          war(DTR("depth controller did not start a pitch loop calibration"));
          m_pitch_phase = PP_DONE;
          signalCompletion();
          return;
        }

        if (!m_yoyo_ing)
          return;

        yoyoMotion(false);
      }

      //! State of the depth controller during the pitch loop calibration.
      void
      consume(const IMC::EntityState* msg)
      {
        if (msg->getSource() != getSystemId() || msg->getSourceEntity() != m_depth_eid)
          return;

        if (m_pitch_phase == PP_REQUESTED && msg->description == m_state_calibrating)
        {
          m_pitch_phase = PP_CALIBRATING;
          return;
        }

        if (m_pitch_phase != PP_CALIBRATING || msg->description == m_state_calibrating)
          return;

        m_pitch_phase = PP_DONE;
        if (msg->description == m_state_calibrated)
          inf(DTR("pitch loop calibrated"));
        else
          war(DTR("pitch loop calibration ended without a new controller"));

        signalCompletion();
      }

      void
      consume(const IMC::EulerAngles* msg)
      {
        // Update Direct Cosine Matrix.
        if (m_args.compass_calib && m_calibrating)
        {
          auto itr = m_channels.find(msg->getSourceEntity());
          if (itr != m_channels.end())
            itr->second.ccal.updateDCM(*msg);
        }
      }

      void
      consume(const IMC::MagneticField* msg)
      {
        // Update stabilized magnetic field.
        if (m_args.compass_calib && m_calibrating)
        {
          auto itr = m_channels.find(msg->getSourceEntity());
          if (itr != m_channels.end())
            itr->second.ccal.updateField(*msg);
        }
      }

      void
      onPathControlState(const IMC::PathControlState* pcs)
      {
        if (m_pitch_phase != PP_NONE)
        {
          if (m_pitch_phase == PP_DONE)
            return;

          if (pcs->flags & IMC::PathControlState::FL_NEAR)
          {
            war(DTR("pitch loop calibration leg over before the calibration"));
            m_pitch_phase = PP_DONE;
            signalCompletion();
            return;
          }

          signalProgress(pcs->eta);
          return;
        }

        if ((pcs->flags & IMC::PathControlState::FL_LOITERING) && !m_yoyo_ing)
        {
          setControl(IMC::CL_PATH | IMC::CL_PITCH);

          m_path.flags |= IMC::DesiredPath::FL_NO_Z;

          yoyoMotion(true);
          m_yoyo_ing = true;

          dispatch(m_path);
        }
        else if ((pcs->flags & IMC::PathControlState::FL_LOITERING) && m_yoyo_ing && !m_calibrating)
        {
          bool inbounds = false;

          // if amplitude is too short, do not check if between bounds
          if (m_amplitude <= c_min_amplitude)
            inbounds = true;
          else if (m_path.end_z_units == IMC::Z_ALTITUDE)
            inbounds = m_yoyo->isBetweenBounds(m_estate.alt);
          else if (m_path.end_z_units == IMC::Z_DEPTH)
            inbounds = m_yoyo->isBetweenBounds(m_estate.depth);

          if (inbounds)
          {
            m_calibrating = true;
            m_last_psi = m_estate.psi;
            m_accum_psi = 0.0;
          }
        }
        else if ((pcs->flags & IMC::PathControlState::FL_LOITERING) && m_calibrating)
        {
          if (m_duration)
          {
            double now = Clock::get();

            if (m_end_time < 0)
            {
              m_end_time = now + m_duration;
              debug("will now loiter for %d seconds", m_duration);
            }
            else if (now >= m_end_time)
            {
              calibrate(true);
              turnsDone();
              return;
            }
            else
            {
              signalProgress((uint16_t)Math::round(m_end_time - now));
            }
          }

          m_accum_psi += Angles::normalizeRadian(m_estate.psi - m_last_psi);
          m_last_psi = m_estate.psi;

          if (((m_path.flags & IMC::DesiredPath::FL_CCLOCKW) && (m_accum_psi < - m_args.turns * c_two_pi)) ||
              (!(m_path.flags & IMC::DesiredPath::FL_CCLOCKW) && (m_accum_psi > m_args.turns * c_two_pi)))
          {
            debug("described %.1f turns for calibration", m_args.turns);

            calibrate(true);
            turnsDone();
            return;
          }
        }
        else
        {
          if (m_duration > 0)
            signalProgress(pcs->eta + m_duration);
          else
            signalProgress();
        }
      }

      //! The turns are over: complete, or go on with the pitch loop
      //! calibration.
      void
      turnsDone(void)
      {
        if (m_args.pitch_calib)
          startPitchLeg(false);
        else
          signalCompletion();
      }

      //! Start the straight leg of the pitch loop calibration at the
      //! depth of the maneuver and request the calibration.
      //! @param[in] to_target leg towards the maneuver's location, else
      //! along the current heading.
      void
      startPitchLeg(bool to_target)
      {
        m_yoyo_ing = false;

        if (m_depth_eid == DUNE_IMC_CONST_UNK_EID)
        {
          war(DTR("no depth controller '%s', pitch loop not calibrated"), m_args.depth_label.c_str());
          m_pitch_phase = PP_DONE;
          signalCompletion();
          return;
        }

        double lat = 0.0;
        double lon = 0.0;
        Coordinates::toWGS84(m_estate, lat, lon);

        double bearing = m_estate.psi;
        if (to_target)
        {
          double range = 0.0;
          WGS84::getNEBearingAndRange(lat, lon, m_path.end_lat, m_path.end_lon, &bearing, &range);
        }

        double end_lat = lat;
        double end_lon = lon;
        WGS84::displace(m_args.leg_length * std::cos(bearing), m_args.leg_length * std::sin(bearing),
                        &end_lat, &end_lon);

        IMC::DesiredPath leg;
        leg.start_lat = lat;
        leg.start_lon = lon;
        leg.start_z = m_path.end_z;
        leg.start_z_units = m_path.end_z_units;
        leg.end_lat = end_lat;
        leg.end_lon = end_lon;
        leg.end_z = m_path.end_z;
        leg.end_z_units = m_path.end_z_units;
        leg.speed = m_path.speed;
        leg.speed_units = m_path.speed_units;
        leg.lradius = 0;
        leg.flags = IMC::DesiredPath::FL_START;

        setControl(IMC::CL_PATH);
        dispatch(leg);

        IMC::Calibration calib;
        calib.duration = 0;
        calib.setDestinationEntity(m_depth_eid);
        dispatch(calib);

        m_pitch_phase = PP_REQUESTED;
        m_pitch_request = Clock::get();
        inf(DTR("pitch loop calibration leg of %.0f m"), m_args.leg_length);
      }

      //! Run compass calibration.
      //! @param[in] send_magnetic Send magnetic field parameters.
      void
      calibrate(bool send_magnetic)
      {
        if (!m_args.compass_calib)
          return;

        for (auto& itr : m_channels)
        {
          CalibrationChannel& channel = itr.second;
          Math::Matrix params = channel.ccal.getCalibrationParams();

          // Fill message and send to bus.
          channel.mfield.x = params(0);
          channel.mfield.y = params(1);
          channel.mfield.z = params(2);

          // Dispatch magnetic data.
          if (send_magnetic)
            dispatch(channel.mfield);
        }

        if (send_magnetic)
          m_calibrated = true;
      }

      //! Clear calibration data of all AHRS channels.
      void
      clearCalibration(void)
      {
        for (auto& itr : m_channels)
          itr.second.ccal.clear();
      }

      //! Yoyo motion update
      //! @param[in] startup whether or not the motion is starting right now
      void
      yoyoMotion(bool startup)
      {
        if (m_estate.alt < 0 && m_zunits == IMC::Z_ALTITUDE)
        {
          clearCalibration();
          signalNoAltitude();
          return;
        }

        double v = m_yoyo->update(startup, m_estate.depth, m_estate.alt, m_estate.theta);

        if ((v == m_pitch.value) && m_dispatched)
          return;

        // Dispatch pitch message
        m_pitch.value = v;
        dispatch(m_pitch);

        m_dispatched = true;
      }
    };
  }
}

DUNE_TASK
