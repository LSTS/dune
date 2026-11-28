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
// Author: João Bogas                                                       *
//***************************************************************************

// ISO C++ 98 headers.
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

// DUNE headers.
#include <DUNE/DUNE.hpp>

// Local headers.
#include "MPC.hpp"
#include "Calibration.hpp"

using DUNE_NAMESPACES;

namespace Control
{
  namespace AUV
  {
    namespace Depth
    {
      //! Depth controller: linear model predictive control at pitch
      //! reference level, with a Kalman filter that estimates the trim
      //! (buoyancy) and a pitch offset. The depth reference is held along
      //! the horizon, unless "Plan Preview" is enabled: then, while a Goto of
      //! the plan runs, the controller sees the depth of the next maneuver
      //! from the time the Goto is due to end, and starts the change of
      //! depth before it.
      //!
      //! The task turns the depth reference into a pitch reference; the
      //! autopilot (Control.AUV.Attitude with "External Depth Controller"
      //! enabled) tracks it with its pitch loop. It commands pitch only while
      //! it is active ("Active", e.g. from the start actions of a plan) and
      //! the depth loop is enabled with a depth reference. Activate only one
      //! depth controller of this kind at a time.
      //!
      //! The model parameters are those of the identified vehicle model
      //! and the gains of the pitch loop are those deployed in the
      //! autopilot: the controller predicts with them, it does not set them.
      //!
      //! The models of the speed schedule are computed when the
      //! parameters change, which takes a few milliseconds per speed on a
      //! desktop computer.
      //!
      //! Pitch loop test ("Calibration -- Enabled"): on an IMC Calibration
      //! message addressed to this entity (e.g. from a calibration maneuver),
      //! the controller waits until it holds a depth steadily (deeper than
      //! the minimum depth, within 0.5 m of the reference for the settling
      //! time, at speed, not turning) and then adds a square wave to its
      //! pitch reference for the duration of the test, with the depth loop
      //! closed. The test is aborted when the depth error, a change of the
      //! depth reference, a turn, a low speed or the saturation of the fin
      //! command of the pitch controller goes past its limit, or when the
      //! depth control stops. The entity state is "calibrating" from the
      //! request to the end of the calibration.
      //!
      //! After the test, the pitch model (a, c, b, tau) is fitted to the
      //! record with the pitch controller of the autopilot simulated as
      //! deployed (its gains are parameters of this task), in a thread of
      //! its own, and logged with a second-order estimate of the response
      //! time of the pitch loop. A controller is rebuilt from the fitted
      //! model with the tuning rule of the deployed one (Tuning; depth rate
      //! weight "Calibration -- Depth Rate Horizon" lags), and certified at
      //! the speed of the test (Certificate): it must be stable with
      //! "Calibration -- Minimum Gain Margin" on fitted models whose pitch
      //! loop response time covers both estimates, widened by
      //! "Calibration -- Certificate Range", and with "Calibration -- Extra
      //! Fin Delay". When it passes, the rebuilt controller replaces the
      //! current one at the start of a solve period with the depth within
      //! 0.5 m of its reference, taking over its estimates and its pitch
      //! reference, and the entity state is "calibrated"; its model and
      //! weights are reported (IMC EntityParameters). The calibrated
      //! controller stays until the next calibration, a restart of the
      //! task, or a change of its parameters (which apply on top of the
      //! calibrated values). When the certificate fails or the test is
      //! aborted, the current controller is kept.
      //!
      //! @author João Bogas
      namespace MPC
      {
        //! Pitch loop test parameters.
        struct TestArguments
        {
          //! Accept test requests.
          bool enabled;
          //! Amplitude of the square wave (rad).
          double amplitude;
          //! Half period of the square wave (s).
          double half_period;
          //! Duration of the test (s).
          double duration;
          //! Minimum depth (m).
          double min_depth;
          //! Time the depth must be held before the test (s).
          double settle_time;
          //! Time allowed for the conditions of the test to be met (s).
          double start_timeout;
          //! Largest depth error during the test (m).
          double max_error;
          //! Largest fraction of a window with the fin command saturated.
          double max_saturation;
          //! Largest yaw rate, averaged over one second (rad/s).
          double max_turn_rate;
          //! Smallest forward speed (m/s).
          double min_speed;
          //! Fin command limit of the pitch controller (rad).
          double max_fin;
          //! Integral gain and integral limit (rad) of the pitch controller.
          double pitch_ki;
          double pitch_ilim;
          //! Depth rate weight of the rebuilt controller, in lags T_eq.
          double rate_horizon;
          //! Certificate: widening of the range of the response time,
          //! smallest gain margin (dB), extra fin delay (s).
          double widen;
          double min_margin;
          double extra_delay;
        };

        //! %Task arguments.
        struct Arguments
        {
          //! Controller parameters.
          MPC::Arguments ctl;
          //! Preview the depth of the next maneuver of the plan.
          bool preview;
          //! Entity label of the plan engine.
          std::string engine_label;
          //! Log controller parcels.
          bool log_parcels;
          //! Nominal time step.
          double nominal_step;
          //! Pitch loop test.
          TestArguments test;
        };

        //! Phases of the pitch loop test.
        enum TestPhase
        {
          //! No test.
          TP_NONE,
          //! Requested, waiting for its conditions.
          TP_WAITING,
          //! Square wave on.
          TP_RUNNING,
          //! Fitting.
          TP_FITTING,
          //! Certified controller waiting to replace the current one.
          TP_APPLYING
        };

        //! Window of the fin saturation check (s).
        static const double c_test_window = 20.0;
        //! Largest depth error before the test (m).
        static const double c_test_settled = 0.5;
        //! Change of the depth reference that aborts the test (m).
        static const double c_test_zref_change = 0.05;
        //! Margin to the fin limit counted as saturation (rad).
        static const double c_test_fin_margin = 0.1 * DUNE::Math::c_pi / 180.0;
        //! Largest delay of the pitch model fit (s).
        static const double c_fit_max_delay = 0.3;
        //! Largest delay of the second-order fit (s).
        static const double c_fit_max_step_delay = 1.0;
        //! Plants of the certificate.
        static const unsigned c_cert_points = 5;

        struct Task: public Tasks::Task
        {
          //! Depth loop enabled.
          bool m_loop;
          //! Vertical reference is a depth.
          bool m_depth_mode;
          //! Depth reference.
          double m_zref;
          //! Commanding pitch.
          bool m_running;
          //! Control loops scope.
          uint32_t m_scope_ref;
          //! Time between estimated states.
          Time::Delta m_delta;
          //! Pitch reference.
          IMC::DesiredPitch m_pitch;
          //! Controller.
          MPC m_ctl;
          //! Controller parcels.
          IMC::ControlParcel m_parcel;
          //! True until the first parameter update.
          bool m_first;
          //! Plan of the preview: identifier, depth of each maneuver (when
          //! it is a depth) and the maneuver that follows each one.
          std::string m_plan_id;
          std::map<std::string, double> m_man_depth;
          std::map<std::string, std::string> m_man_next;
          //! Current maneuver of the plan, and whether it is a Goto.
          std::string m_man_id;
          bool m_man_goto;
          //! Time the current maneuver is due to end (s, < 0 unknown).
          double m_man_end;
          //! Entity of the plan engine.
          unsigned m_engine_eid;
          //! Pitch loop test: phase, time limit of the request, time the
          //! depth has been held since, depth reference of the test.
          TestPhase m_test;
          double m_test_deadline;
          double m_test_settled;
          double m_test_zref;
          //! Pitch loop test record and samples with the fin saturated in
          //! the current window.
          PitchRecord m_rec;
          unsigned m_test_sat;
          //! Last fin command of the pitch controller and whether one was received.
          double m_fin;
          bool m_fin_valid;
          //! Calibration thread.
          Calibration* m_cal;
          //! Certified controller waiting to replace the current one.
          MPC* m_next;
          //! Yaw rate over the last second.
          std::vector<double> m_yaw_rate;
          unsigned m_yaw_index;
          double m_yaw_sum;
          //! Task arguments.
          Arguments m_args;

          Task(const std::string& name, Tasks::Context& ctx):
            Tasks::Task(name, ctx),
            m_loop(false),
            m_depth_mode(false),
            m_zref(0.0),
            m_running(false),
            m_scope_ref(0),
            m_first(true),
            m_man_goto(false),
            m_man_end(-1.0),
            m_engine_eid(DUNE_IMC_CONST_UNK_EID),
            m_test(TP_NONE),
            m_test_deadline(0.0),
            m_test_settled(-1.0),
            m_test_zref(0.0),
            m_test_sat(0),
            m_fin(0.0),
            m_fin_valid(false),
            m_cal(NULL),
            m_next(NULL),
            m_yaw_index(0),
            m_yaw_sum(0.0)
          {
            paramActive(Tasks::Parameter::SCOPE_MANEUVER, Tasks::Parameter::VISIBILITY_USER, false);

            param("Heave Gain", m_args.ctl.heave_gain)
            .defaultValue("1.0018")
            .minimumValue("0.3")
            .maximumValue("2.0")
            .description("Model: depth rate per unit of forward speed times sin(pitch) (g)");

            param("Heave Lag", m_args.ctl.heave_lag)
            .defaultValue("0.25")
            .minimumValue("0.05")
            .units(Units::Second)
            .description("Model: lag from pitch to depth rate (Tz)");

            param("Pitch Damping", m_args.ctl.pitch_damping)
            .defaultValue("2.0747")
            .minimumValue("0.0")
            .description("Model: pitch rate damping per unit of forward speed (a), in 1/m");

            param("Pitch Fin Gain", m_args.ctl.pitch_fin_gain)
            .defaultValue("0.8666")
            .minimumValue("0.01")
            .description("Model: pitch acceleration per radian of fin command and "
                         "squared forward speed (b), in rad/m^2");

            param("Pitch Restoring Stiffness", m_args.ctl.pitch_stiffness)
            .defaultValue("0.1157")
            .minimumValue("0.0")
            .description("Model: pitch restoring acceleration per sin(pitch) (c), in rad/s^2");

            param("Pitch Loop Delay", m_args.ctl.pitch_delay)
            .defaultValue("0.3")
            .minimumValue("0.0")
            .maximumValue("2.0")
            .units(Units::Second)
            .description("Model: delay from fin command to fin (tau)");

            param("Pitch Controller -- Proportional Gain", m_args.ctl.pitch_kp)
            .defaultValue("1.5")
            .minimumValue("0.01")
            .description("Proportional gain of the pitch controller deployed in the autopilot");

            param("Pitch Controller -- Derivative Gain", m_args.ctl.pitch_kd)
            .defaultValue("0.5")
            .minimumValue("0.0")
            .description("Derivative gain of the pitch controller deployed in the autopilot");

            param("Pitch Controller -- Reference Derivative", m_args.ctl.pitch_ref_rate)
            .defaultValue("true")
            .description("True when the pitch controller of the autopilot differentiates the pitch "
                         "reference (Control.AUV.Attitude with 'Altitude Control -- Enabled')");

            param("Control Period", m_args.ctl.timestep)
            .defaultValue("0.05")
            .minimumValue("0.01")
            .maximumValue("1.0")
            .units(Units::Second)
            .description("Period of the estimated state, at which the model is discretised");

            param("Minimum Scheduled Speed", m_args.ctl.speed_min)
            .defaultValue("0.3")
            .minimumValue("0.1")
            .units(Units::MeterPerSecond)
            .description("Lowest forward speed with a model. Slower speeds use this model");

            param("Maximum Scheduled Speed", m_args.ctl.speed_max)
            .defaultValue("2.0")
            .minimumValue("0.1")
            .units(Units::MeterPerSecond)
            .description("Highest forward speed with a model. Faster speeds use this model");

            param("Speed Schedule Step", m_args.ctl.speed_step)
            .defaultValue("0.02")
            .minimumValue("0.005")
            .units(Units::MeterPerSecond)
            .description("One model is computed per step of forward speed. The model of the "
                         "nearest speed to the measured one is used");

            param("Horizon", m_args.ctl.horizon)
            .defaultValue("20.0")
            .minimumValue("2.0")
            .maximumValue("60.0")
            .units(Units::Second)
            .description("Prediction horizon");

            param("Solve Period", m_args.ctl.solve_period)
            .defaultValue("0.5")
            .minimumValue("0.05")
            .maximumValue("5.0")
            .units(Units::Second)
            .description("Period of the optimisation. The pitch reference ramps to the new "
                         "value during this period");

            param("Move Steps", m_args.ctl.moves)
            .defaultValue("0, 1, 2, 3, 4, 5, 6, 8, 10, 13, 17, 22, 28")
            .description("Solve periods of the horizon at which the pitch reference may change "
                         "(move blocking). The first must be 0");

            param("Depth Weight", m_args.ctl.depth_weight)
            .defaultValue("1.0")
            .minimumValue("0.001")
            .description("Weight of the depth error (qz), in 1/m^2");

            param("Depth Rate Weight", m_args.ctl.rate_weight)
            .defaultValue("61.15")
            .minimumValue("0.0")
            .description("Weight of the depth rate (qv), in 1/(m/s)^2");

            param("Move Weight", m_args.ctl.move_weight)
            .defaultValue("24.83")
            .minimumValue("0.001")
            .description("Weight of the changes of the pitch reference (rd), in 1/rad^2");

            param("Maximum Pitch Reference Rate", m_args.ctl.move_limit)
            .defaultValue("5.0")
            .minimumValue("0.1")
            .units(Units::DegreePerSecond)
            .description("Maximum rate of the pitch reference");

            param("Trim Estimator Time Constant", m_args.ctl.trim_time)
            .defaultValue("2.979")
            .minimumValue("0.2")
            .maximumValue("50.0")
            .units(Units::Second)
            .description("Time constant of the trim (buoyancy) estimate of the Kalman filter");

            param("Pitch Offset Estimator Time Constant", m_args.ctl.offset_time)
            .defaultValue("5.586")
            .minimumValue("0.2")
            .maximumValue("50.0")
            .units(Units::Second)
            .description("Time constant of the pitch offset estimate of the Kalman filter");

            param("Maximum Pitch Reference", m_args.ctl.max_pitch)
            .defaultValue("15.0")
            .minimumValue("1.0")
            .maximumValue("30.0")
            .units(Units::Degree)
            .description("Maximum pitch reference");

            param("Surface Depth", m_args.ctl.surface_depth)
            .defaultValue("0.5")
            .units(Units::Meter)
            .description("Depth below which the trim and pitch offset estimates are frozen");

            param("Initial Trim", m_args.ctl.initial_trim)
            .defaultValue("-0.103")
            .description("Initial trim estimate H, in m^2/s^2 (depth rate at zero pitch times speed)");

            param("Depth Limit", m_args.ctl.depth_limit)
            .defaultValue("1000.0")
            .minimumValue("1.0")
            .units(Units::Meter)
            .description("Depth the predicted trajectory should not pass (soft constraint). "
                         "The default leaves it without effect");

            param("Constraint Weight", m_args.ctl.slack_weight)
            .defaultValue("20.0")
            .minimumValue("0.1")
            .description("Weight of the violation of the depth constraints, relative to the "
                         "depth weight times the number of solve periods of the horizon");

            param("Maximum Solver Iterations", m_args.ctl.max_iterations)
            .defaultValue("500")
            .minimumValue("5")
            .maximumValue("5000")
            .description("Iteration budget of one optimisation. When it is not enough, the "
                         "previous plan is followed for one more solve period");

            param("Plan Preview", m_args.preview)
            .defaultValue("false")
            .description("While a Goto of the plan runs, predict with the depth of the next "
                         "maneuver from the time the Goto is due to end, so that the change of "
                         "depth starts before it");

            param("Plan Engine Entity Label", m_args.engine_label)
            .defaultValue("Plan Engine")
            .description("Entity label of the plan engine, which dispatches the plan that starts");

            param("Log PID Parcels", m_args.log_parcels)
            .defaultValue("true")
            .description("Log the pitch reference target of the last optimisation (p), the pitch "
                         "offset estimate (i), the solver iterations (d, negative when the "
                         "iteration budget was not enough) and the trim estimate (a)");

            param("Nominal Time Step", m_args.nominal_step)
            .defaultValue("0.05")
            .minimumValue("0.01")
            .maximumValue("1.0")
            .units(Units::Second)
            .description("Time step used when the time between estimated states is not valid");

            param("Calibration -- Enabled", m_args.test.enabled)
            .defaultValue("false")
            .description("Run a pitch loop test when an IMC Calibration message addressed to this "
                         "entity arrives (e.g. from a calibration maneuver)");

            param("Calibration -- Amplitude", m_args.test.amplitude)
            .defaultValue("3.0")
            .minimumValue("0.5")
            .maximumValue("6.0")
            .units(Units::Degree)
            .description("Amplitude of the square wave added to the pitch reference");

            param("Calibration -- Half Period", m_args.test.half_period)
            .defaultValue("10.0")
            .minimumValue("2.0")
            .units(Units::Second)
            .description("Half period of the square wave");

            param("Calibration -- Duration", m_args.test.duration)
            .defaultValue("60.0")
            .minimumValue("60.0")
            .maximumValue("300.0")
            .units(Units::Second)
            .description("Duration of the test");

            param("Calibration -- Minimum Depth", m_args.test.min_depth)
            .defaultValue("3.0")
            .minimumValue("1.0")
            .units(Units::Meter)
            .description("Smallest depth of the test");

            param("Calibration -- Settling Time", m_args.test.settle_time)
            .defaultValue("10.0")
            .minimumValue("0.0")
            .units(Units::Second)
            .description("Time the depth must be held within 0.5 m of its reference before the test");

            param("Calibration -- Start Timeout", m_args.test.start_timeout)
            .defaultValue("120.0")
            .minimumValue("10.0")
            .units(Units::Second)
            .description("Time allowed after a request for the conditions of the test to be met");

            param("Calibration -- Maximum Depth Error", m_args.test.max_error)
            .defaultValue("2.5")
            .minimumValue("0.5")
            .units(Units::Meter)
            .description("Depth error that aborts the test");

            param("Calibration -- Maximum Fin Saturation", m_args.test.max_saturation)
            .defaultValue("0.3")
            .minimumValue("0.0")
            .maximumValue("1.0")
            .description("Fraction of a 20 s window with the fin command of the pitch controller at "
                         "its limit that aborts the test");

            param("Calibration -- Maximum Yaw Rate", m_args.test.max_turn_rate)
            .defaultValue("4.0")
            .minimumValue("0.5")
            .units(Units::DegreePerSecond)
            .description("Yaw rate, averaged over one second, that aborts the test");

            param("Calibration -- Minimum Speed", m_args.test.min_speed)
            .defaultValue("0.5")
            .minimumValue("0.1")
            .units(Units::MeterPerSecond)
            .description("Forward speed below which the test is aborted");

            param("Pitch Controller -- Maximum Fin Command", m_args.test.max_fin)
            .defaultValue("25.0")
            .minimumValue("1.0")
            .units(Units::Degree)
            .description("Fin command limit of the pitch controller deployed in the autopilot");

            param("Pitch Controller -- Integral Gain", m_args.test.pitch_ki)
            .defaultValue("0.09")
            .minimumValue("0.0")
            .description("Integral gain of the pitch controller deployed in the autopilot");

            param("Pitch Controller -- Integral Limit", m_args.test.pitch_ilim)
            .defaultValue("1.0")
            .minimumValue("0.0")
            .units(Units::Degree)
            .description("Integral limit of the pitch controller deployed in the autopilot "
                         "(no limit when zero)");

            param("Calibration -- Depth Rate Horizon", m_args.test.rate_horizon)
            .defaultValue("3.0")
            .minimumValue("0.5")
            .maximumValue("10.0")
            .description("Depth rate weight of the controller rebuilt from the fitted model, "
                         "(horizon x T_eq)^2, with T_eq the lag from the pitch reference to the "
                         "depth rate of the fitted model");

            param("Calibration -- Certificate Range", m_args.test.widen)
            .defaultValue("1.3")
            .minimumValue("1.0")
            .maximumValue("3.0")
            .description("Factor by which the range of the pitch loop response time between the "
                         "two estimates is widened, both ways, for the certificate");

            param("Calibration -- Minimum Gain Margin", m_args.test.min_margin)
            .defaultValue("3.0")
            .minimumValue("0.0")
            .description("Smallest gain margin at the pitch reference, in dB, for the certificate");

            param("Calibration -- Extra Fin Delay", m_args.test.extra_delay)
            .defaultValue("0.2")
            .minimumValue("0.0")
            .maximumValue("1.0")
            .units(Units::Second)
            .description("Extra fin delay the rebuilt controller must be stable with");

            bind<IMC::Calibration>(this);
            bind<IMC::ControlLoops>(this);
            bind<IMC::DesiredControl>(this);
            bind<IMC::DesiredZ>(this);
            bind<IMC::EstimatedState>(this);
            bind<IMC::ManeuverControlState>(this);
            bind<IMC::PlanControlState>(this);
            bind<IMC::PlanSpecification>(this);
          }

          void
          onUpdateParameters(void)
          {
            if (paramChanged(m_args.ctl.max_pitch))
              m_args.ctl.max_pitch = Angles::radians(m_args.ctl.max_pitch);

            if (paramChanged(m_args.ctl.move_limit))
              m_args.ctl.move_limit = Angles::radians(m_args.ctl.move_limit);

            if (paramChanged(m_args.test.amplitude))
              m_args.test.amplitude = Angles::radians(m_args.test.amplitude);

            if (paramChanged(m_args.test.max_turn_rate))
              m_args.test.max_turn_rate = Angles::radians(m_args.test.max_turn_rate);

            if (paramChanged(m_args.test.max_fin))
              m_args.test.max_fin = Angles::radians(m_args.test.max_fin);

            if (paramChanged(m_args.test.pitch_ilim))
              m_args.test.pitch_ilim = Angles::radians(m_args.test.pitch_ilim);

            if (paramChanged(m_args.ctl.timestep))
            {
              const unsigned n = static_cast<unsigned>(std::max(Solver::roundEven(1.0 / m_args.ctl.timestep), 1L));
              m_yaw_rate.assign(n, 0.0);
              m_yaw_index = 0;
              m_yaw_sum = 0.0;
            }

            const double start = Clock::get();
            const bool valid = m_ctl.setup(m_args.ctl, m_first || paramChanged(m_args.ctl.initial_trim));
            m_first = false;

            if (!valid)
              throw std::runtime_error(DTR("invalid model or controller parameters"));

            debug("%u models computed in %0.2f s", m_ctl.getModelCount(), Clock::get() - start);
          }

          void
          onEntityResolution(void)
          {
            try
            {
              m_engine_eid = resolveEntity(m_args.engine_label);
            }
            catch (...)
            {
              m_engine_eid = DUNE_IMC_CONST_UNK_EID;
            }
          }

          void
          onResourceInitialization(void)
          {
            setEntityState(IMC::EntityState::ESTA_NORMAL, Status::CODE_IDLE);
          }

          void
          onResourceRelease(void)
          {
            if (m_cal != NULL)
            {
              m_cal->stopAndJoin();
              delete m_cal;
              m_cal = NULL;
            }

            delete m_next;
            m_next = NULL;
          }

          void
          onDeactivation(void)
          {
            stop();
          }

          //! Pitch loop test request.
          void
          consume(const IMC::Calibration* msg)
          {
            if (msg->getDestinationEntity() != getEntityId())
              return;

            if (!m_args.test.enabled)
            {
              war(DTR("pitch loop test requested but disabled"));
              return;
            }

            if (m_test != TP_NONE)
            {
              war(DTR("pitch loop test requested while one is in progress"));
              return;
            }

            inf(DTR("pitch loop test requested"));
            m_test = TP_WAITING;
            m_test_deadline = Clock::get() + m_args.test.start_timeout;
            m_test_settled = -1.0;
            reportState();
          }

          //! Fin command of the pitch controller.
          void
          consume(const IMC::DesiredControl* msg)
          {
            if (msg->getSource() != getSystemId())
              return;

            if (!(msg->flags & IMC::DesiredControl::FL_M))
              return;

            m_fin = msg->m;
            m_fin_valid = true;
          }

          void
          consume(const IMC::ControlLoops* msg)
          {
            if (!(msg->mask & IMC::CL_DEPTH))
              return;

            if (msg->scope_ref < m_scope_ref)
              return;

            m_scope_ref = msg->scope_ref;
            m_loop = (msg->enable == IMC::ControlLoops::CL_ENABLE);

            if (!m_loop)
            {
              m_depth_mode = false;
              stop();
            }
          }

          void
          consume(const IMC::DesiredZ* msg)
          {
            if (msg->getSource() != getSystemId())
              return;

            m_depth_mode = (msg->z_units == IMC::Z_DEPTH);
            m_zref = msg->value;

            if (!m_depth_mode)
              stop();
          }

          //! Depth of a maneuver, when it holds one depth.
          //! @param[in] man maneuver.
          //! @param[out] depth depth (m).
          //! @return true if the maneuver holds one depth.
          static bool
          maneuverDepth(const IMC::Message* man, double& depth)
          {
            float z = 0.0f;
            uint8_t units = IMC::Z_NONE;

            switch (man->getId())
            {
              case DUNE_IMC_GOTO:
                z = static_cast<const IMC::Goto*>(man)->z;
                units = static_cast<const IMC::Goto*>(man)->z_units;
                break;
              case DUNE_IMC_LOITER:
                z = static_cast<const IMC::Loiter*>(man)->z;
                units = static_cast<const IMC::Loiter*>(man)->z_units;
                break;
              case DUNE_IMC_STATIONKEEPING:
                z = static_cast<const IMC::StationKeeping*>(man)->z;
                units = static_cast<const IMC::StationKeeping*>(man)->z_units;
                break;
              case DUNE_IMC_ROWS:
                z = static_cast<const IMC::Rows*>(man)->z;
                units = static_cast<const IMC::Rows*>(man)->z_units;
                break;
              case DUNE_IMC_ROWSCOVERAGE:
                z = static_cast<const IMC::RowsCoverage*>(man)->z;
                units = static_cast<const IMC::RowsCoverage*>(man)->z_units;
                break;
              case DUNE_IMC_COMPASSCALIBRATION:
                z = static_cast<const IMC::CompassCalibration*>(man)->z;
                units = static_cast<const IMC::CompassCalibration*>(man)->z_units;
                break;
              default:
                return false;
            }

            depth = z;
            return units == IMC::Z_DEPTH;
          }

          //! Keep the depths and the order of the maneuvers of a plan
          //! that starts. The plan engine dispatches it; its source may be
          //! the system that sent the plan.
          void
          consume(const IMC::PlanSpecification* msg)
          {
            if (msg->getSourceEntity() != m_engine_eid)
              return;

            m_plan_id = msg->plan_id;
            m_man_depth.clear();
            m_man_next.clear();

            IMC::MessageList<IMC::PlanManeuver>::const_iterator m = msg->maneuvers.begin();
            for (; m != msg->maneuvers.end(); ++m)
            {
              double depth = 0.0;
              if (!(*m)->data.isNull() && maneuverDepth((*m)->data.get(), depth))
                m_man_depth[(*m)->maneuver_id] = depth;
            }

            // The first transition out of each maneuver.
            IMC::MessageList<IMC::PlanTransition>::const_iterator t = msg->transitions.begin();
            for (; t != msg->transitions.end(); ++t)
            {
              if (m_man_next.find((*t)->source_man) == m_man_next.end())
                m_man_next[(*t)->source_man] = (*t)->dest_man;
            }
          }

          void
          consume(const IMC::PlanControlState* msg)
          {
            if (msg->getSource() != getSystemId())
              return;

            const bool running = (msg->state == IMC::PlanControlState::PCS_EXECUTING) && (msg->plan_id == m_plan_id);
            const std::string id = running ? msg->man_id : std::string();
            if (id != m_man_id)
              m_man_end = -1.0;

            m_man_id = id;
            m_man_goto = running && (msg->man_type == DUNE_IMC_GOTO);
          }

          //! Time the maneuver is due to end, from its progress.
          void
          consume(const IMC::ManeuverControlState* msg)
          {
            if (msg->getSource() != getSystemId())
              return;

            if (msg->state == IMC::ManeuverControlState::MCS_EXECUTING && msg->eta != 0xFFFF)
              m_man_end = msg->getTimeStamp() + msg->eta;
            else
              m_man_end = -1.0;
          }

          //! Preview the depth of the next maneuver while a Goto runs.
          void
          updatePreview(double now)
          {
            if (!m_args.preview || !m_man_goto || m_man_end < 0.0)
            {
              m_ctl.clearPreview();
              return;
            }

            std::map<std::string, std::string>::const_iterator n = m_man_next.find(m_man_id);
            if (n == m_man_next.end())
            {
              m_ctl.clearPreview();
              return;
            }

            std::map<std::string, double>::const_iterator d = m_man_depth.find(n->second);
            if (d == m_man_depth.end())
            {
              m_ctl.clearPreview();
              return;
            }

            m_ctl.setPreview(m_man_end - now, d->second);
          }

          //! Run the controller while the task is active, the depth loop is
          //! enabled and the vertical reference is a depth.
          void
          consume(const IMC::EstimatedState* msg)
          {
            if (msg->getSource() != getSystemId())
              return;

            double timestep = m_delta.getDelta();
            if (timestep <= 0.0 || timestep > 4.0 * m_args.nominal_step)
              timestep = m_args.nominal_step;

            if (!m_yaw_rate.empty())
            {
              m_yaw_sum += msg->r - m_yaw_rate[m_yaw_index];
              m_yaw_rate[m_yaw_index] = msg->r;
              m_yaw_index = (m_yaw_index + 1) % m_yaw_rate.size();
            }

            if (m_test == TP_WAITING && Clock::get() > m_test_deadline)
              endTest(DTR("conditions not met in time"));

            checkCalibration();

            if (!isActive() || !m_loop || !m_depth_mode)
              return;

            // Depth rate, as in the autopilot.
            const double rate = -std::sin(msg->theta) * msg->u
                                + std::cos(msg->theta) * (std::sin(msg->phi) * msg->v + std::cos(msg->phi) * msg->w);

            if (!m_running)
            {
              m_ctl.activate(msg->depth, rate, msg->theta);
              m_running = true;
              reportState();
            }

            if (m_test == TP_APPLYING && m_ctl.isSolveDue() && std::fabs(msg->depth - m_zref) < c_test_settled)
              apply();

            updatePreview(msg->getTimeStamp());
            m_pitch.value = m_ctl.step(m_zref, msg->depth, msg->theta, msg->u);
            m_pitch.value = test(msg, m_pitch.value);
            dispatch(m_pitch);

            if (m_args.log_parcels)
            {
              const fp32_t iterations = static_cast<fp32_t>(m_ctl.getIterations());
              m_parcel.p = static_cast<fp32_t>(m_ctl.getTarget());
              m_parcel.i = static_cast<fp32_t>(m_ctl.getPitchOffset());
              m_parcel.d = m_ctl.isFallback() ? -iterations : iterations;
              m_parcel.a = static_cast<fp32_t>(m_ctl.getTrim());
              dispatch(m_parcel);
            }
          }

          //! Pitch loop test, at each control step while commanding pitch.
          //! @param[in] msg estimated state.
          //! @param[in] pitch pitch reference of the controller (rad).
          //! @return pitch reference to command (rad).
          double
          test(const IMC::EstimatedState* msg, double pitch)
          {
            if (m_test == TP_NONE || m_test == TP_FITTING || m_test == TP_APPLYING)
              return pitch;

            const double error = std::fabs(msg->depth - m_zref);
            const double yaw_rate = m_yaw_rate.empty() ? 0.0 : m_yaw_sum / m_yaw_rate.size();

            if (m_test == TP_WAITING)
            {
              const bool steady = msg->depth >= m_args.test.min_depth && error < c_test_settled
                                  && std::fabs(yaw_rate) < m_args.test.max_turn_rate
                                  && msg->u >= m_args.test.min_speed && m_fin_valid;
              const double now = msg->getTimeStamp();

              if (!steady)
              {
                m_test_settled = -1.0;
                return pitch;
              }

              if (m_test_settled < 0.0)
                m_test_settled = now;

              if (now - m_test_settled < m_args.test.settle_time)
                return pitch;

              m_test = TP_RUNNING;
              m_test_zref = m_zref;
              m_test_sat = 0;
              m_rec = PitchRecord();
              inf(DTR("pitch loop test started at %.1f m"), m_zref);
            }

            // Abort conditions.
            const char* abort = NULL;
            if (error > m_args.test.max_error)
              abort = DTR("depth error");
            else if (std::fabs(m_zref - m_test_zref) > c_test_zref_change)
              abort = DTR("depth reference changed");
            else if (msg->depth < m_args.test.min_depth - m_args.test.max_error)
              abort = DTR("too shallow");
            else if (msg->depth > m_args.ctl.depth_limit)
              abort = DTR("past the depth limit");
            else if (std::fabs(yaw_rate) > m_args.test.max_turn_rate)
              abort = DTR("turning");
            else if (msg->u < m_args.test.min_speed)
              abort = DTR("speed too low");

            if (abort)
            {
              endTest(abort);
              return pitch;
            }

            // Square wave, starting up.
            const double dt = m_args.ctl.timestep;
            const size_t k = m_rec.pref.size();
            const size_t half = static_cast<size_t>(std::max(Solver::roundEven(m_args.test.half_period / dt), 1L));
            const double wave = ((k / half) % 2 == 0) ? m_args.test.amplitude : -m_args.test.amplitude;
            const double out = Solver::trim(pitch + wave, -m_args.ctl.max_pitch, m_args.ctl.max_pitch);

            m_rec.pref.push_back(out);
            m_rec.theta.push_back(msg->theta);
            m_rec.q.push_back(msg->q);
            m_rec.m.push_back(m_fin);
            m_rec.u.push_back(msg->u);
            if (std::fabs(m_fin) >= m_args.test.max_fin - c_test_fin_margin)
              ++m_test_sat;

            const size_t window = static_cast<size_t>(Solver::roundEven(c_test_window / dt));
            if (m_rec.pref.size() % window == 0)
            {
              if (m_test_sat > m_args.test.max_saturation * static_cast<double>(window))
              {
                endTest(DTR("fin command saturated"));
                return out;
              }
              m_test_sat = 0;
            }

            if (m_rec.pref.size() >= static_cast<size_t>(Solver::roundEven(m_args.test.duration / dt)))
              testDone();

            return out;
          }

          //! The square wave of the test is over: start the calibration.
          void
          testDone(void)
          {
            inf(DTR("pitch loop test done: %u samples"), static_cast<unsigned>(m_rec.pref.size()));

            Calibration::Input in;
            in.rec = m_rec;
            in.pitch_loop = pitchLoop();
            in.timestep = m_args.ctl.timestep;
            in.window = c_test_window;
            in.max_delay = c_fit_max_delay;
            in.max_step_delay = c_fit_max_step_delay;
            in.args = m_args.ctl;
            in.trim = m_ctl.getTrim();
            in.rate_horizon = m_args.test.rate_horizon;
            in.widen = m_args.test.widen;
            in.points = c_cert_points;
            in.min_margin = m_args.test.min_margin;
            in.extra_delay = m_args.test.extra_delay;
            m_rec = PitchRecord();

            m_cal = new Calibration(in);
            m_cal->start();
            m_test = TP_FITTING;
            reportState();
          }

          //! Pitch controller of the autopilot.
          PitchLoop
          pitchLoop(void) const
          {
            PitchLoop pl;
            pl.kp = m_args.ctl.pitch_kp;
            pl.ki = m_args.test.pitch_ki;
            pl.kd = m_args.ctl.pitch_kd;
            pl.ilim = m_args.test.pitch_ilim;
            pl.max_fin = m_args.test.max_fin;
            pl.ref_rate = m_args.ctl.pitch_ref_rate;
            return pl;
          }

          //! Take the result of the calibration thread when it is done.
          void
          checkCalibration(void)
          {
            if (m_cal == NULL || !m_cal->isDead())
              return;

            m_cal->join();
            const Calibration::Output out = m_cal->getOutput();
            MPC* next = m_cal->releaseController();
            delete m_cal;
            m_cal = NULL;

            if (!out.valid)
            {
              delete next;
              endTest(out.reason.c_str());
              return;
            }

            const PitchModel& md = out.fit.model;
            inf(DTR("pitch loop fit in %.2f s at %.2f m/s: a %.4f, c %.4f, b %.4f, tau %.2f s, "
                    "test VAF %.1f %%, t63 %.2f s (second order %.2f s)"),
                out.seconds, out.speed, md.a, md.c, md.b, md.tau, out.fit.vaf, out.t63, out.step.t63);

            const Certificate::Result& c = out.cert;
            for (size_t i = 0; i < c.points.size(); ++i)
            {
              const Certificate::Point& p = c.points[i];
              debug("certificate: t63 x %.2f (b x %.3f): rho %.4f, gain margin %.1f dB up, %.1f dB down",
                    p.ratio, p.fin_scale, p.margins.rho, p.margins.up, p.margins.down);
            }

            inf(DTR("rebuilt controller (T_eq %.2f s: depth rate weight %.2f, move weight %.2f, "
                    "trim %.2f s, pitch offset %.2f s): certificate %s, t63 x %.2f to %.2f, "
                    "%u of %u plants checked, rho with extra fin delay %.4f"),
                out.lag, out.args.rate_weight, out.args.move_weight, out.args.trim_time, out.args.offset_time,
                c.passed ? DTR("passed") : DTR("failed"), c.low, c.high, static_cast<unsigned>(c.points.size()),
                c_cert_points, c.rho_delay);

            if (next == NULL)
            {
              endTest(out.reason.empty() ? DTR("certificate failed, current controller kept") : out.reason.c_str());
              return;
            }

            m_next = next;
            m_test = TP_APPLYING;

            // Not commanding pitch: nothing to wait for.
            if (!m_running)
              apply();
          }

          //! Replace the controller by the certified one.
          void
          apply(void)
          {
            m_next->adopt(m_ctl);
            std::swap(m_ctl, *m_next);
            delete m_next;
            m_next = NULL;
            m_args.ctl = m_ctl.getArguments();
            m_test = TP_NONE;

            const MPC::Arguments& a = m_args.ctl;
            inf(DTR("calibrated controller applied: pitch damping %.4f, restoring stiffness %.4f, fin gain %.4f, "
                    "delay %.2f s"), a.pitch_damping, a.pitch_stiffness, a.pitch_fin_gain, a.pitch_delay);

            IMC::EntityParameters ep;
            ep.name = getEntityLabel();
            addParameter(ep, "Pitch Damping", a.pitch_damping);
            addParameter(ep, "Pitch Restoring Stiffness", a.pitch_stiffness);
            addParameter(ep, "Pitch Fin Gain", a.pitch_fin_gain);
            addParameter(ep, "Pitch Loop Delay", a.pitch_delay);
            addParameter(ep, "Depth Rate Weight", a.rate_weight);
            addParameter(ep, "Move Weight", a.move_weight);
            addParameter(ep, "Trim Estimator Time Constant", a.trim_time);
            addParameter(ep, "Pitch Offset Estimator Time Constant", a.offset_time);
            dispatch(ep);

            setEntityState(IMC::EntityState::ESTA_NORMAL, Status::CODE_CALIBRATED);
          }

          //! Add a parameter to a report.
          static void
          addParameter(IMC::EntityParameters& ep, const char* name, double value)
          {
            IMC::EntityParameter p;
            p.name = name;
            p.value = String::str("%.6g", value);
            ep.params.push_back(p);
          }

          //! End a calibration without a result.
          //! @param[in] reason reason.
          void
          endTest(const char* reason)
          {
            war(DTR("pitch loop calibration stopped: %s"), reason);
            m_test = TP_NONE;
            m_rec = PitchRecord();
            reportState();
          }

          //! Entity state: calibrating while a test is requested or runs,
          //! else active while commanding pitch, else idle.
          void
          reportState(void)
          {
            if (m_test != TP_NONE)
              setEntityState(IMC::EntityState::ESTA_NORMAL, Status::CODE_CALIBRATING);
            else if (m_running)
              setEntityState(IMC::EntityState::ESTA_NORMAL, Status::CODE_ACTIVE);
            else
              setEntityState(IMC::EntityState::ESTA_NORMAL, Status::CODE_IDLE);
          }

          //! Stop commanding pitch.
          void
          stop(void)
          {
            if (!m_running)
              return;

            m_running = false;
            debug("%u optimisations, %u iterative, %u over the iteration budget",
                  m_ctl.getSolves(), m_ctl.getIterativeSolves(), m_ctl.getBudgetHits());

            if (m_test == TP_RUNNING)
              endTest(DTR("depth control stopped"));
            else
              reportState();
          }

          void
          onMain(void)
          {
            while (!stopping())
            {
              waitForMessages(1.0);
              checkCalibration();
            }
          }
        };
      }
    }
  }
}

DUNE_TASK
